/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Json.JsonArray, its views and iterators
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.hpp"

using JsonSlot = rt::ValueSlot<wdj::IJsonValue *>;

namespace
{
    /*
     * Item access shared by the array, its views and iterators. A view or iterator passes the version
     * it was made at and gets E_CHANGED_STATE once the array has changed since.
     */
    HRESULT
    ItemCount(
        _In_ JsonItems &Items,
        _In_opt_ const ULONG *Version,
        _Out_ UINT32 *Count)
    {
        std::scoped_lock Lock(Items.Lock);
        if (Version && *Version != Items.Version)
            return E_CHANGED_STATE;
        *Count = static_cast<UINT32>(Items.Items.size());
        return S_OK;
    }

    HRESULT
    ItemAt(
        _In_ JsonItems &Items,
        _In_opt_ const ULONG *Version,
        _In_ UINT32 Index,
        _Out_ wdj::IJsonValue **Value)
    {
        *Value = nullptr;

        std::scoped_lock Lock(Items.Lock);
        if (Version && *Version != Items.Version)
            return E_CHANGED_STATE;
        if (Index >= Items.Items.size())
            return E_BOUNDS;
        return Items.Items[Index].CopyOut(Value);
    }

    bool
    SameObject(
        _In_opt_ IUnknown *Left,
        _In_opt_ IUnknown *Right)
    {
        rt::ComPtr<IUnknown> LeftIdentity;
        rt::ComPtr<IUnknown> RightIdentity;

        if (Left == Right)
            return true;
        if (!Left || !Right)
            return false;
        Left->QueryInterface(IID_IUnknown, LeftIdentity.PutVoid());
        Right->QueryInterface(IID_IUnknown, RightIdentity.PutVoid());
        return LeftIdentity.Get() == RightIdentity.Get();
    }

    /* Finds the first item that is the same object as Value */
    HRESULT
    ItemIndex(
        _In_ JsonItems &Items,
        _In_opt_ const ULONG *Version,
        _In_opt_ wdj::IJsonValue *Value,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found)
    {
        *Index = 0;
        *Found = FALSE;

        std::scoped_lock Lock(Items.Lock);
        if (Version && *Version != Items.Version)
            return E_CHANGED_STATE;
        for (size_t Position = 0; Position < Items.Items.size(); Position++)
        {
            rt::ComPtr<wdj::IJsonValue> Item;
            if (FAILED(Items.Items[Position].CopyOut(Item.Put())))
                continue;
            if (SameObject(Item.Get(), Value))
            {
                *Index = static_cast<UINT32>(Position);
                *Found = TRUE;
                break;
            }
        }
        return S_OK;
    }

    HRESULT
    ItemCopy(
        _In_ JsonItems &Items,
        _In_opt_ const ULONG *Version,
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) wdj::IJsonValue **Values,
        _Out_ UINT32 *Actual)
    {
        UINT32 Copied = 0;

        *Actual = 0;
        for (UINT32 Index = 0; Index < Capacity; Index++)
            Values[Index] = nullptr;

        std::scoped_lock Lock(Items.Lock);
        if (Version && *Version != Items.Version)
            return E_CHANGED_STATE;
        if (Start > Items.Items.size())
            return E_BOUNDS;
        for (size_t Position = Start; Position < Items.Items.size() && Copied < Capacity; Position++)
        {
            const HRESULT Status = Items.Items[Position].CopyOut(&Values[Copied]);
            if (FAILED(Status))
            {
                while (Copied)
                {
                    Values[--Copied]->Release();
                    Values[Copied] = nullptr;
                }
                return Status;
            }
            Copied++;
        }
        *Actual = Copied;
        return S_OK;
    }

    class JsonArrayIterator final : public rt::Object<JsonArrayIterator, wfc::IIterator<wdj::IJsonValue *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Json.IJsonValue>"; }

        JsonArrayIterator(
            _In_ std::shared_ptr<JsonItems> Items,
            _In_ ULONG Version) noexcept : m_Items(std::move(Items)), m_Version(Version)
        {
        }

        STDMETHODIMP
        get_Current(
            wdj::IJsonValue **Current) override
        {
            if (!Current)
                return E_POINTER;
            return ItemAt(*m_Items, &m_Version, m_Position, Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            UINT32 Count = 0;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            const HRESULT Status = ItemCount(*m_Items, &m_Version, &Count);
            if (SUCCEEDED(Status))
                *HasCurrent = m_Position < Count;
            return Status;
        }

        /* Moving past the end stays at the end and reports false */
        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            UINT32 Count = 0;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            const HRESULT Status = ItemCount(*m_Items, &m_Version, &Count);
            if (FAILED(Status))
                return Status;
            if (m_Position < Count)
                m_Position++;
            *HasCurrent = m_Position < Count;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wdj::IJsonValue **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            const HRESULT Status = ItemCopy(*m_Items, &m_Version, m_Position, Capacity, Items, Actual);
            if (SUCCEEDED(Status))
                m_Position += *Actual;
            return Status;
        }

    private:
        std::shared_ptr<JsonItems> m_Items;
        ULONG m_Version;
        UINT32 m_Position = 0;
    };

    HRESULT
    MakeIterator(
        _In_ const std::shared_ptr<JsonItems> &Items,
        _In_ ULONG Version,
        _Out_ wfc::IIterator<wdj::IJsonValue *> **Iterator)
    {
        return rt::MakeAs<wfc::IIterator<wdj::IJsonValue *>>(new (std::nothrow) JsonArrayIterator(Items, Version), Iterator);
    }

    class JsonArrayView final
        : public rt::Object<JsonArrayView, wfc::IVectorView<wdj::IJsonValue *>, wfc::IIterable<wdj::IJsonValue *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Json.IJsonValue>"; }

        JsonArrayView(
            _In_ std::shared_ptr<JsonItems> Items,
            _In_ ULONG Version) noexcept : m_Items(std::move(Items)), m_Version(Version)
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wdj::IJsonValue **Item) override
        {
            if (!Item)
                return E_POINTER;
            return ItemAt(*m_Items, &m_Version, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = 0;
            return ItemCount(*m_Items, &m_Version, Size);
        }

        STDMETHODIMP
        IndexOf(
            wdj::IJsonValue *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            return ItemIndex(*m_Items, &m_Version, Item, Index, Found);
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            wdj::IJsonValue **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return ItemCopy(*m_Items, &m_Version, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        First(
            wfc::IIterator<wdj::IJsonValue *> **Iterator) override
        {
            if (!Iterator)
                return E_POINTER;
            return MakeIterator(m_Items, m_Version, Iterator);
        }

    private:
        std::shared_ptr<JsonItems> m_Items;
        ULONG m_Version;
    };
}

JsonArray::JsonArray() : m_Items(std::make_shared<JsonItems>())
{
}

/* IJsonValue: an array is only ever an array, and reports bad out pointers as E_INVALIDARG */

STDMETHODIMP
JsonArray::get_ValueType(
    wdj::JsonValueType *Type)
{
    if (!Type)
        return E_INVALIDARG;
    *Type = wdj::JsonValueType_Array;
    return S_OK;
}

STDMETHODIMP
JsonArray::Stringify(
    HSTRING *Text)
{
    if (!Text)
        return E_INVALIDARG;
    return JsonStringify(this, Text);
}

STDMETHODIMP
JsonArray::ToString(
    HSTRING *Text)
{
    return Stringify(Text);
}

STDMETHODIMP
JsonArray::GetString(
    HSTRING *Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonArray::GetNumber(
    DOUBLE *Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonArray::GetBoolean(
    boolean *Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonArray::GetObject(
    wdj::IJsonObject **Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonArray::GetArray(
    wdj::IJsonArray **Value)
{
    if (!Value)
        return E_INVALIDARG;
    *Value = this;
    AddRef();
    return S_OK;
}

/* IJsonArray: the item at Index, read through its own getter */

STDMETHODIMP
JsonArray::GetObjectAt(
    UINT32 Index,
    wdj::IJsonObject **Value)
{
    rt::ComPtr<wdj::IJsonValue> Item;

    if (!Value)
        return E_INVALIDARG;
    const HRESULT Status = ItemAt(*m_Items, nullptr, Index, Item.Put());
    if (FAILED(Status))
        return Status;
    return Item->GetObject(Value);
}

STDMETHODIMP
JsonArray::GetArrayAt(
    UINT32 Index,
    wdj::IJsonArray **Value)
{
    rt::ComPtr<wdj::IJsonValue> Item;

    if (!Value)
        return E_INVALIDARG;
    const HRESULT Status = ItemAt(*m_Items, nullptr, Index, Item.Put());
    if (FAILED(Status))
        return Status;
    return Item->GetArray(Value);
}

STDMETHODIMP
JsonArray::GetStringAt(
    UINT32 Index,
    HSTRING *Value)
{
    rt::ComPtr<wdj::IJsonValue> Item;

    if (!Value)
        return E_INVALIDARG;
    const HRESULT Status = ItemAt(*m_Items, nullptr, Index, Item.Put());
    if (FAILED(Status))
        return Status;
    return Item->GetString(Value);
}

STDMETHODIMP
JsonArray::GetNumberAt(
    UINT32 Index,
    DOUBLE *Value)
{
    rt::ComPtr<wdj::IJsonValue> Item;

    if (!Value)
        return E_INVALIDARG;
    const HRESULT Status = ItemAt(*m_Items, nullptr, Index, Item.Put());
    if (FAILED(Status))
        return Status;
    return Item->GetNumber(Value);
}

STDMETHODIMP
JsonArray::GetBooleanAt(
    UINT32 Index,
    boolean *Value)
{
    rt::ComPtr<wdj::IJsonValue> Item;

    if (!Value)
        return E_INVALIDARG;
    const HRESULT Status = ItemAt(*m_Items, nullptr, Index, Item.Put());
    if (FAILED(Status))
        return Status;
    return Item->GetBoolean(Value);
}

/* IVector */

STDMETHODIMP
JsonArray::GetAt(
    UINT32 Index,
    wdj::IJsonValue **Item)
{
    if (!Item)
        return E_INVALIDARG;
    return ItemAt(*m_Items, nullptr, Index, Item);
}

STDMETHODIMP
JsonArray::get_Size(
    UINT32 *Size)
{
    if (!Size)
        return E_INVALIDARG;
    return ItemCount(*m_Items, nullptr, Size);
}

STDMETHODIMP
JsonArray::GetView(
    wfc::IVectorView<wdj::IJsonValue *> **View)
{
    ULONG Version;

    if (!View)
        return E_INVALIDARG;
    {
        std::scoped_lock Lock(m_Items->Lock);
        Version = m_Items->Version;
    }
    return rt::MakeAs<wfc::IVectorView<wdj::IJsonValue *>>(new (std::nothrow) JsonArrayView(m_Items, Version), View);
}

STDMETHODIMP
JsonArray::IndexOf(
    wdj::IJsonValue *Item,
    UINT32 *Index,
    boolean *Found)
{
    if (!Item || !Index || !Found)
        return E_INVALIDARG;
    return ItemIndex(*m_Items, nullptr, Item, Index, Found);
}

STDMETHODIMP
JsonArray::SetAt(
    UINT32 Index,
    wdj::IJsonValue *Item)
{
    JsonSlot Slot;

    if (!Item)
        return E_INVALIDARG;
    const HRESULT Status = Slot.Store(Item, true);
    if (FAILED(Status))
        return Status;

    std::scoped_lock Lock(m_Items->Lock);
    if (Index >= m_Items->Items.size())
        return E_BOUNDS;
    m_Items->Items[Index] = std::move(Slot);
    m_Items->Version++;
    return S_OK;
}

STDMETHODIMP
JsonArray::InsertAt(
    UINT32 Index,
    wdj::IJsonValue *Item)
{
    JsonSlot Slot;

    if (!Item)
        return E_INVALIDARG;
    const HRESULT Status = Slot.Store(Item, true);
    if (FAILED(Status))
        return Status;

    std::scoped_lock Lock(m_Items->Lock);
    if (Index > m_Items->Items.size())
        return E_BOUNDS;
    try
    {
        m_Items->Items.insert(m_Items->Items.begin() + Index, std::move(Slot));
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    m_Items->Version++;
    return S_OK;
}

STDMETHODIMP
JsonArray::RemoveAt(
    UINT32 Index)
{
    std::scoped_lock Lock(m_Items->Lock);
    if (Index >= m_Items->Items.size())
        return E_BOUNDS;
    m_Items->Items.erase(m_Items->Items.begin() + Index);
    m_Items->Version++;
    return S_OK;
}

STDMETHODIMP
JsonArray::Append(
    wdj::IJsonValue *Item)
{
    JsonSlot Slot;

    if (!Item)
        return E_INVALIDARG;
    const HRESULT Status = Slot.Store(Item, true);
    if (FAILED(Status))
        return Status;

    std::scoped_lock Lock(m_Items->Lock);
    try
    {
        m_Items->Items.push_back(std::move(Slot));
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    m_Items->Version++;
    return S_OK;
}

STDMETHODIMP
JsonArray::RemoveAtEnd()
{
    std::scoped_lock Lock(m_Items->Lock);
    if (m_Items->Items.empty())
        return E_BOUNDS;
    m_Items->Items.pop_back();
    m_Items->Version++;
    return S_OK;
}

STDMETHODIMP
JsonArray::Clear()
{
    std::scoped_lock Lock(m_Items->Lock);
    m_Items->Items.clear();
    m_Items->Version++;
    return S_OK;
}

/* Clears the items first, then fills Items from Start; a start past the end is E_BOUNDS */
STDMETHODIMP
JsonArray::GetMany(
    UINT32 Start,
    UINT32 Capacity,
    wdj::IJsonValue **Items,
    UINT32 *Actual)
{
    if (!Actual || (Capacity && !Items))
        return E_INVALIDARG;
    return ItemCopy(*m_Items, nullptr, Start, Capacity, Items, Actual);
}

/* Appends one item at a time, so a null item empties the array and fails */
STDMETHODIMP
JsonArray::ReplaceAll(
    UINT32 Count,
    wdj::IJsonValue **Items)
{
    HRESULT Status = Clear();

    if (Count && !Items)
        return E_INVALIDARG;
    for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
    {
        Status = Append(Items[Index]);
        if (FAILED(Status))
            Clear();
    }
    return Status;
}

STDMETHODIMP
JsonArray::First(
    wfc::IIterator<wdj::IJsonValue *> **Iterator)
{
    ULONG Version;

    if (!Iterator)
        return E_INVALIDARG;
    {
        std::scoped_lock Lock(m_Items->Lock);
        Version = m_Items->Version;
    }
    return MakeIterator(m_Items, Version, Iterator);
}

STDMETHODIMP
JsonArray::Write(
    UINT32 Depth,
    JsonText &Out)
{
    std::vector<rt::ComPtr<wdj::IJsonValue>> Values;

    if (Depth >= JsonDepthLimit)
        return JsonTooDeep;

    /* Copy the items out first; an item may be this array again */
    try
    {
        std::scoped_lock Lock(m_Items->Lock);
        Values.resize(m_Items->Items.size());
        for (size_t Index = 0; Index < Values.size(); Index++)
        {
            const HRESULT Status = m_Items->Items[Index].CopyOut(Values[Index].Put());
            if (FAILED(Status))
                return Status;
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    HRESULT Status = Out.Put(L'[');
    for (size_t Index = 0; SUCCEEDED(Status) && Index < Values.size(); Index++)
    {
        if (Index)
            Status = Out.Put(L',');
        if (SUCCEEDED(Status))
            Status = JsonWriteValue(Depth + 1, Values[Index].Get(), Out);
    }
    if (SUCCEEDED(Status))
        Status = Out.Put(L']');
    return Status;
}

namespace
{
    /* Parses a whole input as one array; a missing input is not valid JSON */
    HRESULT
    ParseArray(
        _In_opt_ HSTRING Input,
        _Out_ rt::ComPtr<JsonArray> &Result)
    {
        Result = JsonNew<JsonArray>();
        if (!Result)
            return E_OUTOFMEMORY;
        if (!Input)
            return WEB_E_INVALID_JSON_STRING;

        try
        {
            JsonReader Reader(rt::View(Input));
            return Reader.ReadArray(0, *Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    class JsonArrayFactory final : public rt::ActivationFactory<JsonArrayFactory, wdj::IJsonArrayStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonArray"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            rt::ComPtr<JsonArray> Created = JsonNew<JsonArray>();
            if (!Created)
                return E_OUTOFMEMORY;
            *Instance = Created->Identity();
            (*Instance)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        Parse(
            HSTRING Input,
            wdj::IJsonArray **Value) override
        {
            rt::ComPtr<JsonArray> Parsed;

            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            const HRESULT Status = ParseArray(Input, Parsed);
            if (FAILED(Status))
                return Status;
            *Value = Parsed.Detach();
            return S_OK;
        }

        /* Bad JSON text gives an empty array and false; other failures are returned */
        STDMETHODIMP
        TryParse(
            HSTRING Input,
            wdj::IJsonArray **Result,
            boolean *Succeeded) override
        {
            rt::ComPtr<JsonArray> Parsed;

            if (!Result || !Succeeded)
                return E_INVALIDARG;
            *Result = nullptr;
            *Succeeded = FALSE;

            const HRESULT Status = ParseArray(Input, Parsed);
            if (Status == WEB_E_INVALID_JSON_STRING)
            {
                Parsed = JsonNew<JsonArray>();
                if (!Parsed)
                    return E_OUTOFMEMORY;
            }
            else if (FAILED(Status))
            {
                return Status;
            }
            else
            {
                *Succeeded = TRUE;
            }
            *Result = Parsed.Detach();
            return S_OK;
        }
    };
}

HRESULT
JsonCreateArrayFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<JsonArrayFactory>(Factory);
}
