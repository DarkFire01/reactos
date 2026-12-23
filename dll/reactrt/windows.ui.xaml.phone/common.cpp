/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boxing, dependency property, string and input helpers shared by the controls
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    HINSTANCE Instance;

    namespace
    {
        /* Iterator over a copy of a vector's items */
        class ObjectIterator final : public rt::Object<ObjectIterator, wfc::IIterator<IInspectable *>>
        {
        public:
            explicit ObjectIterator(
                std::vector<rt::ComPtr<IInspectable>> &&Items) noexcept : m_Items(std::move(Items))
            {
            }

            static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Object>"; }

            STDMETHODIMP
            get_Current(
                _Outptr_result_maybenull_ IInspectable **Current) override
            {
                if (!Current)
                    return E_POINTER;
                *Current = nullptr;
                if (m_Index >= m_Items.size())
                    return E_BOUNDS;
                return m_Items[m_Index].CopyTo(Current);
            }

            STDMETHODIMP
            get_HasCurrent(
                _Out_ boolean *HasCurrent) override
            {
                if (!HasCurrent)
                    return E_POINTER;
                *HasCurrent = m_Index < m_Items.size();
                return S_OK;
            }

            STDMETHODIMP
            MoveNext(
                _Out_ boolean *HasCurrent) override
            {
                if (!HasCurrent)
                    return E_POINTER;
                if (m_Index < m_Items.size())
                    m_Index++;
                *HasCurrent = m_Index < m_Items.size();
                return S_OK;
            }

            STDMETHODIMP
            GetMany(
                _In_ UINT32 Capacity,
                _Out_writes_to_(Capacity, *Actual) IInspectable **Items,
                _Out_ UINT32 *Actual) override
            {
                if (!Actual || (Capacity && !Items))
                    return E_POINTER;
                UINT32 Copied = 0;
                while (Copied < Capacity && m_Index < m_Items.size())
                {
                    m_Items[m_Index].CopyTo(&Items[Copied]);
                    Copied++;
                    m_Index++;
                }
                *Actual = Copied;
                return S_OK;
            }

        private:
            std::vector<rt::ComPtr<IInspectable>> m_Items;
            size_t m_Index = 0;
        };

        HRESULT
        CopyRange(
            _In_ const std::vector<rt::ComPtr<IInspectable>> &Source,
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) IInspectable **Items,
            _Out_ UINT32 *Actual)
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > Source.size())
                return E_BOUNDS;

            UINT32 Copied = 0;
            for (size_t Index = Start; Index < Source.size() && Copied < Capacity; Index++)
                Source[Index].CopyTo(&Items[Copied++]);
            *Actual = Copied;
            return S_OK;
        }

        HRESULT
        FindItem(
            _In_ const std::vector<rt::ComPtr<IInspectable>> &Source,
            _In_opt_ IInspectable *Item,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found)
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;

            /* Objects compare by identity */
            rt::ComPtr<IUnknown> Wanted;
            if (Item)
                Item->QueryInterface(IID_IUnknown, Wanted.PutVoid());

            for (size_t Position = 0; Position < Source.size(); Position++)
            {
                rt::ComPtr<IUnknown> Candidate;
                if (Source[Position])
                    Source[Position]->QueryInterface(IID_IUnknown, Candidate.PutVoid());
                if (Candidate.Get() == Wanted.Get())
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        /* Boxed ListPickerFlyoutSelectionMode, as IReference of the enum */
        class SelectionModeReference final
            : public rt::Object<SelectionModeReference, wf::IReference<wuxc::ListPickerFlyoutSelectionMode>, wf::IPropertyValue>
        {
        public:
            explicit SelectionModeReference(
                wuxc::ListPickerFlyoutSelectionMode Value) noexcept : m_Value(Value)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.Foundation.IReference`1<Windows.UI.Xaml.Controls.ListPickerFlyoutSelectionMode>"; }

            STDMETHODIMP
            get_Value(
                _Out_ wuxc::ListPickerFlyoutSelectionMode *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_Value;
                return S_OK;
            }

            STDMETHODIMP
            get_Type(
                _Out_ wf::PropertyType *Type) override
            {
                if (!Type)
                    return E_POINTER;
                *Type = wf::PropertyType_OtherType;
                return S_OK;
            }

            STDMETHODIMP
            get_IsNumericScalar(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            GetInt32(
                _Out_ INT32 *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_Value;
                return S_OK;
            }

            STDMETHODIMP
            GetUInt32(
                _Out_ UINT32 *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = static_cast<UINT32>(m_Value);
                return S_OK;
            }

            /* Every other accessor is not implemented, as in Windows */
            STDMETHODIMP
            GetUInt8(
                _Out_ BYTE *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt16(
                _Out_ INT16 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt16(
                _Out_ UINT16 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt64(
                _Out_ INT64 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt64(
                _Out_ UINT64 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSingle(
                _Out_ FLOAT *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDouble(
                _Out_ DOUBLE *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetChar16(
                _Out_ WCHAR *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetBoolean(
                _Out_ boolean *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetString(
                _Out_ HSTRING *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetGuid(
                _Out_ GUID *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDateTime(
                _Out_ wf::DateTime *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetTimeSpan(
                _Out_ wf::TimeSpan *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetPoint(
                _Out_ wf::Point *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSize(
                _Out_ wf::Size *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetRect(
                _Out_ wf::Rect *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt8Array(
                _Out_ UINT32 *,
                _Out_ BYTE **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt16Array(
                _Out_ UINT32 *,
                _Out_ INT16 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt16Array(
                _Out_ UINT32 *,
                _Out_ UINT16 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt32Array(
                _Out_ UINT32 *,
                _Out_ INT32 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt32Array(
                _Out_ UINT32 *,
                _Out_ UINT32 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt64Array(
                _Out_ UINT32 *,
                _Out_ INT64 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt64Array(
                _Out_ UINT32 *,
                _Out_ UINT64 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSingleArray(
                _Out_ UINT32 *,
                _Out_ FLOAT **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDoubleArray(
                _Out_ UINT32 *,
                _Out_ DOUBLE **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetChar16Array(
                _Out_ UINT32 *,
                _Out_ WCHAR **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetBooleanArray(
                _Out_ UINT32 *,
                _Out_ boolean **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetStringArray(
                _Out_ UINT32 *,
                _Out_ HSTRING **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInspectableArray(
                _Out_ UINT32 *,
                _Out_ IInspectable ***) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetGuidArray(
                _Out_ UINT32 *,
                _Out_ GUID **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDateTimeArray(
                _Out_ UINT32 *,
                _Out_ wf::DateTime **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetTimeSpanArray(
                _Out_ UINT32 *,
                _Out_ wf::TimeSpan **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetPointArray(
                _Out_ UINT32 *,
                _Out_ wf::Point **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSizeArray(
                _Out_ UINT32 *,
                _Out_ wf::Size **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetRectArray(
                _Out_ UINT32 *,
                _Out_ wf::Rect **) override
            {
                return E_NOTIMPL;
            }

        private:
            wuxc::ListPickerFlyoutSelectionMode m_Value;
        };

        HRESULT
        GetPropertyValueStatics(
            _Out_ rt::ComPtr<wf::IPropertyValueStatics> &Statics)
        {
            return GetStatics(L"Windows.Foundation.PropertyValue", Statics);
        }

        /* Reads a boxed value through IReference first, then IPropertyValue */
        template <class T>
        HRESULT
        UnboxValue(
            _In_opt_ IInspectable *Boxed,
            _Out_ T *Value,
            _In_ HRESULT (STDMETHODCALLTYPE wf::IPropertyValue::*Getter)(T *))
        {
            if (!Value)
                return E_POINTER;
            *Value = T();
            if (!Boxed)
                return E_POINTER;

            rt::ComPtr<IInspectable> Holder(Boxed);
            if (auto Reference = Holder.TryAs<wf::IReference<T>>())
                return Reference->get_Value(Value);
            if (auto Property = Holder.TryAs<wf::IPropertyValue>())
                return (Property.Get()->*Getter)(Value);
            return E_NOINTERFACE;
        }
    }

    /* ObjectVector */

    STDMETHODIMP
    ObjectVector::GetAt(
        _In_ UINT32 Index,
        _Outptr_result_maybenull_ IInspectable **Item)
    {
        if (!Item)
            return E_POINTER;
        *Item = nullptr;
        std::scoped_lock Lock(m_Lock);
        if (Index >= m_Items.size())
            return E_BOUNDS;
        return m_Items[Index].CopyTo(Item);
    }

    STDMETHODIMP
    ObjectVector::get_Size(
        _Out_ UINT32 *Size)
    {
        if (!Size)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        *Size = static_cast<UINT32>(m_Items.size());
        return S_OK;
    }

    HRESULT
    ObjectVector::Snapshot(
        _Out_ std::vector<rt::ComPtr<IInspectable>> &Items)
    {
        try
        {
            std::scoped_lock Lock(m_Lock);
            Items = m_Items;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::GetView(
        _COM_Outptr_ wfc::IVectorView<IInspectable *> **View)
    {
        if (!View)
            return E_POINTER;
        *View = nullptr;
        std::vector<rt::ComPtr<IInspectable>> Items;
        const HRESULT Status = Snapshot(Items);
        if (FAILED(Status))
            return Status;
        return rt::MakeAs<wfc::IVectorView<IInspectable *>>(new (std::nothrow) ObjectView(std::move(Items)), View);
    }

    STDMETHODIMP
    ObjectVector::IndexOf(
        _In_opt_ IInspectable *Item,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found)
    {
        std::scoped_lock Lock(m_Lock);
        return FindItem(m_Items, Item, Index, Found);
    }

    STDMETHODIMP
    ObjectVector::SetAt(
        _In_ UINT32 Index,
        _In_opt_ IInspectable *Item)
    {
        std::scoped_lock Lock(m_Lock);
        if (Index >= m_Items.size())
            return E_BOUNDS;
        m_Items[Index] = Item;
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::InsertAt(
        _In_ UINT32 Index,
        _In_opt_ IInspectable *Item)
    {
        try
        {
            std::scoped_lock Lock(m_Lock);
            if (Index > m_Items.size())
                return E_BOUNDS;
            m_Items.insert(m_Items.begin() + Index, rt::ComPtr<IInspectable>(Item));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::RemoveAt(
        _In_ UINT32 Index)
    {
        std::scoped_lock Lock(m_Lock);
        if (Index >= m_Items.size())
            return E_BOUNDS;
        m_Items.erase(m_Items.begin() + Index);
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::Append(
        _In_opt_ IInspectable *Item)
    {
        try
        {
            std::scoped_lock Lock(m_Lock);
            m_Items.emplace_back(Item);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::RemoveAtEnd()
    {
        std::scoped_lock Lock(m_Lock);
        if (m_Items.empty())
            return E_BOUNDS;
        m_Items.pop_back();
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::Clear()
    {
        std::vector<rt::ComPtr<IInspectable>> Old;
        {
            std::scoped_lock Lock(m_Lock);
            Old.swap(m_Items);
        }
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::GetMany(
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) IInspectable **Items,
        _Out_ UINT32 *Actual)
    {
        std::scoped_lock Lock(m_Lock);
        return CopyRange(m_Items, Start, Capacity, Items, Actual);
    }

    STDMETHODIMP
    ObjectVector::ReplaceAll(
        _In_ UINT32 Count,
        _In_reads_(Count) IInspectable **Items)
    {
        if (Count && !Items)
            return E_POINTER;
        try
        {
            std::vector<rt::ComPtr<IInspectable>> Replacement(Items, Items + Count);
            std::scoped_lock Lock(m_Lock);
            m_Items.swap(Replacement);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    ObjectVector::First(
        _COM_Outptr_ wfc::IIterator<IInspectable *> **Iterator)
    {
        if (!Iterator)
            return E_POINTER;
        *Iterator = nullptr;
        std::vector<rt::ComPtr<IInspectable>> Items;
        const HRESULT Status = Snapshot(Items);
        if (FAILED(Status))
            return Status;
        return rt::MakeAs<wfc::IIterator<IInspectable *>>(new (std::nothrow) ObjectIterator(std::move(Items)), Iterator);
    }

    /* ObjectView */

    STDMETHODIMP
    ObjectView::GetAt(
        _In_ UINT32 Index,
        _Outptr_result_maybenull_ IInspectable **Item)
    {
        if (!Item)
            return E_POINTER;
        *Item = nullptr;
        if (Index >= m_Items.size())
            return E_BOUNDS;
        return m_Items[Index].CopyTo(Item);
    }

    STDMETHODIMP
    ObjectView::get_Size(
        _Out_ UINT32 *Size)
    {
        if (!Size)
            return E_POINTER;
        *Size = static_cast<UINT32>(m_Items.size());
        return S_OK;
    }

    STDMETHODIMP
    ObjectView::IndexOf(
        _In_opt_ IInspectable *Item,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found)
    {
        return FindItem(m_Items, Item, Index, Found);
    }

    STDMETHODIMP
    ObjectView::GetMany(
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) IInspectable **Items,
        _Out_ UINT32 *Actual)
    {
        return CopyRange(m_Items, Start, Capacity, Items, Actual);
    }

    STDMETHODIMP
    ObjectView::First(
        _COM_Outptr_ wfc::IIterator<IInspectable *> **Iterator)
    {
        if (!Iterator)
            return E_POINTER;
        *Iterator = nullptr;
        try
        {
            std::vector<rt::ComPtr<IInspectable>> Items = m_Items;
            return rt::MakeAs<wfc::IIterator<IInspectable *>>(new (std::nothrow) ObjectIterator(std::move(Items)), Iterator);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    /* Boxing */

    HRESULT
    BoxInt32(
        _In_ INT32 Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateInt32(Value, Boxed);
    }

    HRESULT
    BoxDouble(
        _In_ DOUBLE Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateDouble(Value, Boxed);
    }

    HRESULT
    BoxBoolean(
        _In_ bool Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateBoolean(Value, Boxed);
    }

    HRESULT
    BoxString(
        _In_opt_ HSTRING Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateString(Value, Boxed);
    }

    HRESULT
    BoxDateTime(
        _In_ wf::DateTime Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateDateTime(Value, Boxed);
    }

    HRESULT
    BoxTimeSpan(
        _In_ wf::TimeSpan Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateTimeSpan(Value, Boxed);
    }

    HRESULT
    BoxPoint(
        _In_ wf::Point Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreatePoint(Value, Boxed);
    }

    HRESULT
    BoxRect(
        _In_ wf::Rect Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        *Boxed = nullptr;
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = GetPropertyValueStatics(Statics);
        return FAILED(Status) ? Status : Statics->CreateRect(Value, Boxed);
    }

    HRESULT
    BoxSelectionMode(
        _In_ wuxc::ListPickerFlyoutSelectionMode Value,
        _COM_Outptr_ IInspectable **Boxed)
    {
        return rt::MakeAs<IInspectable>(new (std::nothrow) SelectionModeReference(Value), Boxed);
    }

    /* A null box reads as the empty string; anything but a string is unexpected */
    HRESULT
    UnboxString(
        _In_opt_ IInspectable *Boxed,
        _Outptr_result_maybenull_ HSTRING *Value)
    {
        *Value = nullptr;
        if (!Boxed)
            return S_OK;

        rt::ComPtr<wf::IPropertyValue> Property;
        HRESULT Status = rt::ComPtr<IInspectable>(Boxed).As(Property);
        if (FAILED(Status))
            return Status;

        wf::PropertyType Type = wf::PropertyType_Empty;
        Status = Property->get_Type(&Type);
        if (FAILED(Status))
            return Status;
        if (Type != wf::PropertyType_String)
            return E_UNEXPECTED;
        return Property->GetString(Value);
    }

    HRESULT
    UnboxInt32(
        _In_opt_ IInspectable *Boxed,
        _Out_ INT32 *Value)
    {
        return UnboxValue<INT32>(Boxed, Value, &wf::IPropertyValue::GetInt32);
    }

    HRESULT
    UnboxDouble(
        _In_opt_ IInspectable *Boxed,
        _Out_ DOUBLE *Value)
    {
        return UnboxValue<DOUBLE>(Boxed, Value, &wf::IPropertyValue::GetDouble);
    }

    HRESULT
    UnboxBoolean(
        _In_opt_ IInspectable *Boxed,
        _Out_ boolean *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        if (!Boxed)
            return E_POINTER;

        rt::ComPtr<IInspectable> Holder(Boxed);
        if (auto Reference = Holder.TryAs<wf::IReference<bool>>())
            return Reference->get_Value(Value);
        if (auto Property = Holder.TryAs<wf::IPropertyValue>())
            return Property->GetBoolean(Value);
        return E_NOINTERFACE;
    }

    HRESULT
    UnboxDateTime(
        _In_opt_ IInspectable *Boxed,
        _Out_ wf::DateTime *Value)
    {
        return UnboxValue<wf::DateTime>(Boxed, Value, &wf::IPropertyValue::GetDateTime);
    }

    HRESULT
    UnboxTimeSpan(
        _In_opt_ IInspectable *Boxed,
        _Out_ wf::TimeSpan *Value)
    {
        return UnboxValue<wf::TimeSpan>(Boxed, Value, &wf::IPropertyValue::GetTimeSpan);
    }

    HRESULT
    UnboxSelectionMode(
        _In_opt_ IInspectable *Boxed,
        _Out_ wuxc::ListPickerFlyoutSelectionMode *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = wuxc::ListPickerFlyoutSelectionMode_Single;
        if (!Boxed)
            return E_POINTER;

        rt::ComPtr<IInspectable> Holder(Boxed);
        if (auto Reference = Holder.TryAs<wf::IReference<wuxc::ListPickerFlyoutSelectionMode>>())
            return Reference->get_Value(Value);

        INT32 Raw = 0;
        const HRESULT Status = UnboxInt32(Boxed, &Raw);
        if (SUCCEEDED(Status))
            *Value = static_cast<wuxc::ListPickerFlyoutSelectionMode>(Raw);
        return Status;
    }

    /* Dependency properties */

    HRESULT
    RegisterProperty(
        _In_z_ PCWSTR Name,
        _In_z_ PCWSTR PropertyType,
        _In_z_ PCWSTR OwnerType,
        _In_ bool Attached,
        _In_opt_ IInspectable *DefaultValue,
        _In_opt_ wux::IPropertyChangedCallback *Changed,
        _Out_ rt::ComPtr<wux::IDependencyProperty> &Property)
    {
        Property.Reset();

        rt::ComPtr<wux::IPropertyMetadataFactory> Metadata;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.PropertyMetadata", Metadata);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> MetadataInner;
        rt::ComPtr<wux::IPropertyMetadata> Created;
        Status = Metadata->CreateInstanceWithDefaultValueAndCallback(DefaultValue, Changed, nullptr, MetadataInner.Put(), Created.Put());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IDependencyPropertyStatics> Statics;
        Status = GetStatics(L"Windows.UI.Xaml.DependencyProperty", Statics);
        if (FAILED(Status))
            return Status;

        rt::StringReference PropertyName(Name);
        rt::StringReference PropertyTypeName(PropertyType);
        rt::StringReference OwnerTypeName(OwnerType);
        const wuxint::TypeName PropertyTypeInfo = { PropertyTypeName.Get(), wuxint::TypeKind_Metadata };
        const wuxint::TypeName OwnerTypeInfo = { OwnerTypeName.Get(), wuxint::TypeKind_Metadata };

        if (Attached)
            return Statics->RegisterAttached(PropertyName.Get(), PropertyTypeInfo, OwnerTypeInfo, Created.Get(), Property.Put());
        return Statics->Register(PropertyName.Get(), PropertyTypeInfo, OwnerTypeInfo, Created.Get(), Property.Put());
    }

    HRESULT
    GetPropertyValue(
        _In_ IInspectable *Object,
        _In_ wux::IDependencyProperty *Property,
        _COM_Outptr_result_maybenull_ IInspectable **Value)
    {
        *Value = nullptr;
        rt::ComPtr<wux::IDependencyObject> Dependency;
        const HRESULT Status = rt::ComPtr<IInspectable>(Object).As(Dependency);
        return FAILED(Status) ? Status : Dependency->GetValue(Property, Value);
    }

    HRESULT
    SetPropertyValue(
        _In_ IInspectable *Object,
        _In_ wux::IDependencyProperty *Property,
        _In_opt_ IInspectable *Value)
    {
        rt::ComPtr<wux::IDependencyObject> Dependency;
        const HRESULT Status = rt::ComPtr<IInspectable>(Object).As(Dependency);
        return FAILED(Status) ? Status : Dependency->SetValue(Property, Value);
    }

    /* Strings and settings */

    HRESULT
    LoadPhoneString(
        _In_ UINT Id,
        _Out_ HSTRING *Value)
    {
        *Value = nullptr;
        PCWSTR Text = nullptr;
        const int Length = LoadStringW(Instance, Id, reinterpret_cast<LPWSTR>(&Text), 0);
        if (Length <= 0 || !Text)
            return HRESULT_FROM_WIN32(ERROR_RESOURCE_NAME_NOT_FOUND);
        return WindowsCreateString(Text, static_cast<UINT32>(Length), Value);
    }

    HRESULT
    OriginateWithString(
        _In_ HRESULT Error,
        _In_ UINT Id)
    {
        rt::String Message;
        if (SUCCEEDED(LoadPhoneString(Id, Message.Put())))
            RoOriginateError(Error, Message.Get());
        return Error;
    }

    /* Windows Phone 8.1 compatibility paths never apply to desktop apps */
    bool
    IsPhoneBlueApp()
    {
        return false;
    }

    /* Apps built for Windows 8.x keep the pre-RS picker look; current apps never are */
    bool
    IsLegacyApp()
    {
        return false;
    }

    HRESULT
    GetKeyboardModifiers(
        _Out_ UINT32 *Modifiers)
    {
        *Modifiers = 0;

        rt::ComPtr<wux::IWindowStatics> Windows;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.Window", Windows);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IWindow> Current;
        Status = Windows->get_Current(Current.Put());
        if (FAILED(Status) || !Current)
            return Status;

        rt::ComPtr<wuc::ICoreWindow> CoreWindow;
        Status = Current->get_CoreWindow(CoreWindow.Put());
        if (FAILED(Status) || !CoreWindow)
            return Status;

        static const struct
        {
            ws::VirtualKey Key;
            UINT32 Modifier;
        } Keys[] = {
            { ws::VirtualKey_Menu, ws::VirtualKeyModifiers_Menu },
            { ws::VirtualKey_Control, ws::VirtualKeyModifiers_Control },
            { ws::VirtualKey_Shift, ws::VirtualKeyModifiers_Shift },
            { ws::VirtualKey_LeftWindows, ws::VirtualKeyModifiers_Windows },
            { ws::VirtualKey_RightWindows, ws::VirtualKeyModifiers_Windows },
        };

        for (const auto &Entry : Keys)
        {
            wuc::CoreVirtualKeyStates State = wuc::CoreVirtualKeyStates_None;
            Status = CoreWindow->GetKeyState(Entry.Key, &State);
            if (FAILED(Status))
                return Status;
            if (State & wuc::CoreVirtualKeyStates_Down)
                *Modifiers |= Entry.Modifier;
        }
        return S_OK;
    }

    HRESULT
    GetLastInputDevice(
        _Out_ wuxi::LastInputDeviceType *Device)
    {
        *Device = wuxi::LastInputDeviceType_None;
        rt::ComPtr<wuxi::IInputManagerStatics> Input;
        const HRESULT Status = GetStatics(L"Windows.UI.Xaml.Input.InputManager", Input);
        return FAILED(Status) ? Status : Input->GetLastInputDeviceType(Device);
    }

    HRESULT
    GetEffectiveSoundMode(
        _In_ wux::IDependencyObject *Element,
        _Out_ wux::ElementSoundMode *Mode)
    {
        *Mode = wux::ElementSoundMode_Default;

        rt::ComPtr<wux::IElementSoundPlayerStatics> Statics;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.ElementSoundPlayer", Statics);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IElementSoundPlayerStaticsPrivate> Private;
        Status = Statics.As(Private);
        return FAILED(Status) ? Status : Private->GetEffectiveSoundMode(Element, Mode);
    }

    HRESULT
    RequestInteractionSound(
        _In_ wux::ElementSoundKind Kind,
        _In_ wux::IDependencyObject *Element)
    {
        rt::ComPtr<wux::IElementSoundPlayerStatics> Statics;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.ElementSoundPlayer", Statics);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IElementSoundPlayerStaticsPrivate> Private;
        Status = Statics.As(Private);
        return FAILED(Status) ? Status : Private->RequestInteractionSoundForElement(Kind, Element);
    }

    HRESULT
    GetPickerTitle(
        _In_ wux::IDependencyObject *Element,
        _In_ UINT DefaultId,
        _Out_ HSTRING *Title)
    {
        *Title = nullptr;

        HRESULT Status = EnsurePickerFlyoutBaseProperties();
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> Boxed;
        Status = Element->GetValue(PickerTitleProperty.Get(), Boxed.Put());
        if (FAILED(Status))
            return Status;

        rt::String Value;
        Status = UnboxString(Boxed.Get(), Value.Put());
        if (FAILED(Status))
            return Status;

        if (!Value.Get())
            return LoadPhoneString(DefaultId, Title);
        *Title = Value.Detach();
        return S_OK;
    }

    HRESULT
    SetDefaultStyleKey(
        _In_ wuxc::IControlProtected *Control,
        _In_z_ PCWSTR TypeName)
    {
        rt::ComPtr<IInspectable> Key;
        const HRESULT Status = BoxString(rt::StringReference(TypeName).Get(), Key.Put());
        return FAILED(Status) ? Status : Control->put_DefaultStyleKey(Key.Get());
    }

    /* Looks a key up in the element's own resources, which also reach the theme dictionaries */
    HRESULT
    LookupResource(
        _In_ wux::IFrameworkElement *Element,
        _In_z_ PCWSTR Key,
        _COM_Outptr_result_maybenull_ IInspectable **Value)
    {
        *Value = nullptr;

        rt::ComPtr<wux::IResourceDictionary> Resources;
        HRESULT Status = Element->get_Resources(Resources.Put());
        if (FAILED(Status) || !Resources)
            return Status;

        rt::ComPtr<wfc::IMap<IInspectable *, IInspectable *>> Map;
        Status = Resources.As(Map);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> BoxedKey;
        Status = BoxString(rt::StringReference(Key).Get(), BoxedKey.Put());
        if (FAILED(Status))
            return Status;

        boolean Found = FALSE;
        Status = Map->HasKey(BoxedKey.Get(), &Found);
        if (FAILED(Status) || !Found)
            return Status;
        return Map->Lookup(BoxedKey.Get(), Value);
    }

    /* A key missing from the application resources fails, so callers fall back to their default */
    HRESULT
    LookupApplicationResource(
        _In_z_ PCWSTR Key,
        _COM_Outptr_ IInspectable **Value)
    {
        *Value = nullptr;

        rt::ComPtr<wux::IApplicationStatics> Statics;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.Application", Statics);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IApplication> Current;
        Status = Statics->get_Current(Current.Put());
        if (FAILED(Status))
            return Status;
        if (!Current)
            return E_UNEXPECTED;

        rt::ComPtr<wux::IResourceDictionary> Resources;
        Status = Current->get_Resources(Resources.Put());
        if (FAILED(Status))
            return Status;
        if (!Resources)
            return E_UNEXPECTED;

        rt::ComPtr<wfc::IMap<IInspectable *, IInspectable *>> Map;
        Status = Resources.As(Map);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> BoxedKey;
        Status = BoxString(rt::StringReference(Key).Get(), BoxedKey.Put());
        if (FAILED(Status))
            return Status;
        return Map->Lookup(BoxedKey.Get(), Value);
    }

    HRESULT
    SetAutomationName(
        _In_ IInspectable *Element,
        _In_ UINT Id)
    {
        rt::ComPtr<wux::IDependencyObject> Dependency;
        HRESULT Status = rt::ComPtr<IInspectable>(Element).As(Dependency);
        if (FAILED(Status))
            return Status;

        rt::String Name;
        Status = LoadPhoneString(Id, Name.Put());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wuxa::IAutomationPropertiesStatics> Automation;
        Status = GetStatics(L"Windows.UI.Xaml.Automation.AutomationProperties", Automation);
        return FAILED(Status) ? Status : Automation->SetName(Dependency.Get(), Name.Get());
    }

    HRESULT
    SetAutomationId(
        _In_ IInspectable *Element,
        _In_z_ PCWSTR Id)
    {
        rt::ComPtr<wux::IDependencyObject> Dependency;
        HRESULT Status = rt::ComPtr<IInspectable>(Element).As(Dependency);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wuxa::IAutomationPropertiesStatics> Automation;
        Status = GetStatics(L"Windows.UI.Xaml.Automation.AutomationProperties", Automation);
        return FAILED(Status) ? Status : Automation->SetAutomationId(Dependency.Get(), rt::StringReference(Id).Get());
    }

    /*
     * Left and right move keyboard focus to the neighboring column, mirrored for right to left
     * layouts. The key counts as handled only when focus actually moved.
     */
    HRESULT
    MoveColumnFocus(
        _In_ wuxi::IKeyRoutedEventArgs *Args,
        _In_opt_ wuxc::IControl *First,
        _In_opt_ wuxc::IControl *Second,
        _In_opt_ wuxc::IControl *Third,
        _In_opt_ wux::IFrameworkElement *Panel)
    {
        boolean Handled = FALSE;
        HRESULT Status = Args->get_Handled(&Handled);
        if (FAILED(Status) || Handled)
            return Status;

        ws::VirtualKey Key = ws::VirtualKey_None;
        Status = Args->get_Key(&Key);
        if (FAILED(Status))
            return Status;
        if (Key != ws::VirtualKey_Left && Key != ws::VirtualKey_Right)
            return S_OK;

        wux::FocusState FirstFocus = wux::FocusState_Unfocused;
        wux::FocusState SecondFocus = wux::FocusState_Unfocused;
        wux::FocusState ThirdFocus = wux::FocusState_Unfocused;
        if (First)
            Status = First->get_FocusState(&FirstFocus);
        if (SUCCEEDED(Status) && Second)
            Status = Second->get_FocusState(&SecondFocus);
        if (SUCCEEDED(Status) && Third)
            Status = Third->get_FocusState(&ThirdFocus);
        if (FAILED(Status))
            return Status;

        wux::FlowDirection Direction = wux::FlowDirection_LeftToRight;
        if (Panel)
        {
            Status = Panel->get_FlowDirection(&Direction);
            if (FAILED(Status))
                return Status;
        }
        const bool Backward = (Key == ws::VirtualKey_Left) == (Direction != wux::FlowDirection_RightToLeft);

        /* The column that takes focus, if any */
        wuxc::IControl *Next = nullptr;
        if (Backward)
        {
            if (SecondFocus != wux::FocusState_Unfocused)
                Next = First;
            else if (ThirdFocus != wux::FocusState_Unfocused)
                Next = Second ? Second : First;
        }
        else
        {
            if (FirstFocus != wux::FocusState_Unfocused)
                Next = Second ? Second : Third;
            else if (SecondFocus != wux::FocusState_Unfocused)
                Next = Third;
        }

        boolean Moved = FALSE;
        if (Next)
        {
            Status = Next->Focus(wux::FocusState_Keyboard, &Moved);
            if (FAILED(Status))
                return Status;
        }
        return Args->put_Handled(Moved);
    }

    HRESULT
    CalculateDateTimePlacement(
        _In_ wux::IFrameworkElement *Target,
        _In_ wuxc::IControl *Presenter,
        _Out_ wf::Point *Position)
    {
        if (!Target || !Presenter || !Position)
            return E_POINTER;

        rt::ComPtr<wux::IUIElement> TargetElement;
        rt::ComPtr<wux::IUIElement> PresenterElement;
        rt::ComPtr<wuxc::IControlProtected> PresenterProtected;
        HRESULT Status = rt::ComPtr<wux::IFrameworkElement>(Target).As(TargetElement);
        if (SUCCEEDED(Status))
            Status = rt::ComPtr<wuxc::IControl>(Presenter).As(PresenterElement);
        if (SUCCEEDED(Status))
            Status = rt::ComPtr<wuxc::IControl>(Presenter).As(PresenterProtected);
        if (FAILED(Status))
            return Status;

        /* Offset of the presenter origin from the center of its highlighted row */
        wf::Point Offset = { 0.0f, 0.0f };
        rt::ComPtr<wux::IUIElement> Highlight;
        Status = GetTemplatePart(PresenterProtected.Get(), L"HighlightRect", Highlight);
        if (FAILED(Status))
            return Status;

        if (Highlight)
        {
            rt::ComPtr<wuxm::IGeneralTransform> ToHighlight;
            Status = PresenterElement->TransformToVisual(Highlight.Get(), ToHighlight.Put());
            if (SUCCEEDED(Status))
                Status = ToHighlight->TransformPoint(Offset, &Offset);
            if (FAILED(Status))
                return Status;

            auto HighlightFrame = Highlight.TryAs<wux::IFrameworkElement>();
            DOUBLE Width = 0.0;
            DOUBLE Height = 0.0;
            if (HighlightFrame)
            {
                Status = HighlightFrame->get_ActualWidth(&Width);
                if (SUCCEEDED(Status))
                    Status = HighlightFrame->get_ActualHeight(&Height);
                if (FAILED(Status))
                    return Status;
            }
            Offset.X -= static_cast<FLOAT>(Width * 0.5);
            Offset.Y -= static_cast<FLOAT>(Height * 0.5);
        }

        /* Move it to the center of the picker, in root coordinates */
        rt::ComPtr<wuxm::IGeneralTransform> ToRoot;
        Status = TargetElement->TransformToVisual(nullptr, ToRoot.Put());
        if (SUCCEEDED(Status))
            Status = ToRoot->TransformPoint(Offset, &Offset);
        if (FAILED(Status))
            return Status;

        DOUBLE TargetWidth = 0.0;
        DOUBLE TargetHeight = 0.0;
        wux::FlowDirection Direction = wux::FlowDirection_LeftToRight;
        Status = Target->get_ActualWidth(&TargetWidth);
        if (SUCCEEDED(Status))
            Status = Target->get_ActualHeight(&TargetHeight);
        if (SUCCEEDED(Status))
            Status = Target->get_FlowDirection(&Direction);
        if (FAILED(Status))
            return Status;

        const FLOAT HalfWidth = static_cast<FLOAT>(TargetWidth * 0.5);
        Offset.X = Direction != wux::FlowDirection_LeftToRight ? Offset.X - HalfWidth : Offset.X + HalfWidth;
        Offset.Y += static_cast<FLOAT>(TargetHeight * 0.5);
        *Position = Offset;
        return S_OK;
    }

    wux::Thickness
    ComputePresenterPadding(
        _In_ const wf::Rect &ContentArea,
        _In_ const wf::Rect &VisibleArea)
    {
        const FLOAT LeftGap = VisibleArea.X - ContentArea.X;
        const FLOAT RightGap = (ContentArea.X + ContentArea.Width) - (VisibleArea.X + VisibleArea.Width);
        const FLOAT BottomGap = (ContentArea.Y + ContentArea.Height) - (VisibleArea.Y + VisibleArea.Height);

        wux::Thickness Padding = {};
        Padding.Left = LeftGap > 0.0f ? LeftGap : 0.0;
        Padding.Right = RightGap > 0.0f ? RightGap : 0.0;
        Padding.Bottom = BottomGap > 0.0f ? BottomGap : 0.0;
        return Padding;
    }

    HRESULT
    WatchOccludedContentArea(
        _In_ IInspectable *Flyout,
        _In_ BackgroundGetter Background)
    {
        rt::ComPtr<wuxcp::IFlyoutBasePrivate> Private;
        HRESULT Status = Flyout->QueryInterface(__uuidof(wuxcp::IFlyoutBasePrivate), Private.PutVoid());
        if (FAILED(Status))
            return Status;

        auto Handler = MakeCallback<wuxcp::IFlyoutOccludedContentAreaChangedHandler>(
            [Background = std::move(Background)](wf::Rect ContentArea, wf::Rect VisibleArea) -> HRESULT {
                auto Border = Background();
                if (!Border)
                    return S_OK;
                return Border->put_Padding(ComputePresenterPadding(ContentArea, VisibleArea));
            });
        if (!Handler)
            return E_OUTOFMEMORY;
        return Private->put_OccludedContentAreaChangedHandler(Handler.Get());
    }

    HRESULT
    ApplyPresenterElevation(
        _In_ IInspectable *Presenter,
        _In_opt_ wuxc::IBorder *Background)
    {
        rt::ComPtr<wuxm::IThemeShadowStaticsPrivate> ShadowStatics;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.Media.ThemeShadow", ShadowStatics);
        if (FAILED(Status))
            return Status;

        boolean DropShadow = FALSE;
        Status = ShadowStatics->get_IsDropShadowMode(&DropShadow);
        if (FAILED(Status))
            return Status;

        /* Without drop shadows the background itself is lifted */
        rt::ComPtr<wux::IUIElement> Target;
        if (DropShadow)
            Status = Presenter->QueryInterface(__uuidof(wux::IUIElement), Target.PutVoid());
        else if (Background)
            Status = Background->QueryInterface(__uuidof(wux::IUIElement), Target.PutVoid());
        else
            Status = E_POINTER;
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IUIElement9> Element9;
        Status = Target.As(Element9);
        if (FAILED(Status))
            return Status;

        wf::Numerics::Vector3 Lift = {};
        Lift.Z = 32.0f;
        Status = Element9->put_Translation(Lift);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wuxm::IThemeShadowFactory> ShadowFactory;
        rt::ComPtr<IInspectable> ShadowInner;
        rt::ComPtr<wuxm::IThemeShadow> ThemeShadow;
        rt::ComPtr<wuxm::IShadow> Shadow;
        rt::ComPtr<wux::IUIElement10> Element10;
        Status = GetStatics(L"Windows.UI.Xaml.Media.ThemeShadow", ShadowFactory);
        if (SUCCEEDED(Status))
            Status = ShadowFactory->CreateInstance(nullptr, ShadowInner.Put(), ThemeShadow.Put());
        if (SUCCEEDED(Status))
            Status = ThemeShadow.As(Shadow);
        if (SUCCEEDED(Status))
            Status = Target.As(Element10);
        if (FAILED(Status))
            return Status;
        return Element10->put_Shadow(Shadow.Get());
    }
}
