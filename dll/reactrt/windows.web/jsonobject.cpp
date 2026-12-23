/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Json.JsonObject
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.hpp"

using JsonEntry = rt::MapEntry<HSTRING, wdj::IJsonValue *>;

JsonObject::JsonObject() : m_State(std::make_shared<JsonMapState>(true))
{
}

HRESULT
JsonObject::Put(
    _In_opt_ HSTRING Name,
    _In_ wdj::IJsonValue *Value,
    _Out_ bool *Replaced) noexcept
{
    *Replaced = false;
    try
    {
        rt::ValueSlot<wdj::IJsonValue *> Slot;
        HRESULT Status = Slot.Store(Value, m_State->Agile);
        if (FAILED(Status))
            return Status;

        std::scoped_lock Lock(m_State->Lock);
        auto *Existing = m_State->Table.Find(Name);
        if (Existing)
        {
            Existing->Entry.Value = std::move(Slot);
            *Replaced = true;
        }
        else
        {
            JsonEntry Entry;
            Status = Entry.Key.Duplicate(Name);
            if (FAILED(Status))
                return Status;
            Entry.Value = std::move(Slot);

            rt::String Kept = Entry.Key;
            m_Names.reserve(m_Names.size() + 1);
            Status = m_State->Table.Add(std::move(Entry));
            if (FAILED(Status))
                return Status;
            m_Names.push_back(std::move(Kept));
        }
        m_State->Version++;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

HRESULT
JsonObject::Find(
    _In_opt_ HSTRING Name,
    _Out_ rt::ComPtr<wdj::IJsonValue> &Value) noexcept
{
    Value.Reset();

    std::scoped_lock Lock(m_State->Lock);
    auto *Found = m_State->Table.Find(Name);
    if (!Found)
        return E_BOUNDS;
    return Found->Entry.Value.CopyOut(Value.Put());
}

/* IJsonValue: an object is only ever an object */

STDMETHODIMP
JsonObject::get_ValueType(
    wdj::JsonValueType *Type)
{
    if (!Type)
        return E_POINTER;
    *Type = wdj::JsonValueType_Object;
    return S_OK;
}

STDMETHODIMP
JsonObject::Stringify(
    HSTRING *Text)
{
    if (!Text)
        return E_POINTER;
    return JsonStringify(this, Text);
}

STDMETHODIMP
JsonObject::ToString(
    HSTRING *Text)
{
    return Stringify(Text);
}

STDMETHODIMP
JsonObject::GetString(
    HSTRING *Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonObject::GetNumber(
    DOUBLE *Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonObject::GetBoolean(
    boolean *Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonObject::GetArray(
    wdj::IJsonArray **Value)
{
    UNREFERENCED_PARAMETER(Value);
    return E_ILLEGAL_METHOD_CALL;
}

STDMETHODIMP
JsonObject::GetObject(
    wdj::IJsonObject **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = this;
    AddRef();
    return S_OK;
}

/* IJsonObject: a missing name is WEB_E_JSON_VALUE_NOT_FOUND, a wrong type comes from the value itself */

STDMETHODIMP
JsonObject::GetNamedValue(
    HSTRING Name,
    wdj::IJsonValue **Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    const HRESULT Status = Find(Name, Found);
    if (Status == E_BOUNDS)
        return WEB_E_JSON_VALUE_NOT_FOUND;
    if (FAILED(Status))
        return Status;
    *Value = Found.Detach();
    return S_OK;
}

/* A null value removes the name */
STDMETHODIMP
JsonObject::SetNamedValue(
    HSTRING Name,
    wdj::IJsonValue *Value)
{
    bool Replaced;

    if (!Value)
        return Remove(Name);
    return Put(Name, Value, &Replaced);
}

STDMETHODIMP
JsonObject::GetNamedObject(
    HSTRING Name,
    wdj::IJsonObject **Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    const HRESULT Status = GetNamedValue(Name, Found.Put());
    if (FAILED(Status))
        return Status;
    return Found->GetObject(Value);
}

STDMETHODIMP
JsonObject::GetNamedArray(
    HSTRING Name,
    wdj::IJsonArray **Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    const HRESULT Status = GetNamedValue(Name, Found.Put());
    if (FAILED(Status))
        return Status;
    return Found->GetArray(Value);
}

STDMETHODIMP
JsonObject::GetNamedString(
    HSTRING Name,
    HSTRING *Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;

    const HRESULT Status = GetNamedValue(Name, Found.Put());
    if (FAILED(Status))
        return Status;
    return Found->GetString(Value);
}

STDMETHODIMP
JsonObject::GetNamedNumber(
    HSTRING Name,
    DOUBLE *Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;

    const HRESULT Status = GetNamedValue(Name, Found.Put());
    if (FAILED(Status))
        return Status;
    return Found->GetNumber(Value);
}

STDMETHODIMP
JsonObject::GetNamedBoolean(
    HSTRING Name,
    boolean *Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;

    const HRESULT Status = GetNamedValue(Name, Found.Put());
    if (FAILED(Status))
        return Status;
    return Found->GetBoolean(Value);
}

/* IJsonObjectWithDefaultValues: only a missing name falls back, every other failure is returned */

STDMETHODIMP
JsonObject::GetNamedValueOrDefault(
    HSTRING Name,
    wdj::IJsonValue *Fallback,
    wdj::IJsonValue **Value)
{
    const HRESULT Status = GetNamedValue(Name, Value);

    if (Status != WEB_E_JSON_VALUE_NOT_FOUND)
        return Status;
    if (Fallback)
        Fallback->AddRef();
    *Value = Fallback;
    return S_OK;
}

STDMETHODIMP
JsonObject::GetNamedObjectOrDefault(
    HSTRING Name,
    wdj::IJsonObject *Fallback,
    wdj::IJsonObject **Value)
{
    const HRESULT Status = GetNamedObject(Name, Value);

    if (Status != WEB_E_JSON_VALUE_NOT_FOUND)
        return Status;
    if (Fallback)
        Fallback->AddRef();
    *Value = Fallback;
    return S_OK;
}

STDMETHODIMP
JsonObject::GetNamedStringOrDefault(
    HSTRING Name,
    HSTRING Fallback,
    HSTRING *Value)
{
    const HRESULT Status = GetNamedString(Name, Value);

    if (Status != WEB_E_JSON_VALUE_NOT_FOUND)
        return Status;
    return WindowsDuplicateString(Fallback, Value);
}

STDMETHODIMP
JsonObject::GetNamedArrayOrDefault(
    HSTRING Name,
    wdj::IJsonArray *Fallback,
    wdj::IJsonArray **Value)
{
    const HRESULT Status = GetNamedArray(Name, Value);

    if (Status != WEB_E_JSON_VALUE_NOT_FOUND)
        return Status;
    if (Fallback)
        Fallback->AddRef();
    *Value = Fallback;
    return S_OK;
}

STDMETHODIMP
JsonObject::GetNamedNumberOrDefault(
    HSTRING Name,
    DOUBLE Fallback,
    DOUBLE *Value)
{
    const HRESULT Status = GetNamedNumber(Name, Value);

    if (Status != WEB_E_JSON_VALUE_NOT_FOUND)
        return Status;
    *Value = Fallback;
    return S_OK;
}

STDMETHODIMP
JsonObject::GetNamedBooleanOrDefault(
    HSTRING Name,
    boolean Fallback,
    boolean *Value)
{
    const HRESULT Status = GetNamedBoolean(Name, Value);

    if (Status != WEB_E_JSON_VALUE_NOT_FOUND)
        return Status;
    *Value = Fallback;
    return S_OK;
}

/* IMap */

STDMETHODIMP
JsonObject::Lookup(
    HSTRING Key,
    wdj::IJsonValue **Value)
{
    rt::ComPtr<wdj::IJsonValue> Found;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    const HRESULT Status = Find(Key, Found);
    if (FAILED(Status))
        return Status;
    *Value = Found.Detach();
    return S_OK;
}

STDMETHODIMP
JsonObject::get_Size(
    UINT32 *Size)
{
    if (!Size)
        return E_POINTER;

    std::scoped_lock Lock(m_State->Lock);
    *Size = m_State->Table.Size();
    return S_OK;
}

STDMETHODIMP
JsonObject::HasKey(
    HSTRING Key,
    boolean *Found)
{
    if (!Found)
        return E_POINTER;

    std::scoped_lock Lock(m_State->Lock);
    *Found = m_State->Table.Find(Key) != nullptr;
    return S_OK;
}

STDMETHODIMP
JsonObject::GetView(
    wfc::IMapView<HSTRING, wdj::IJsonValue *> **View)
{
    if (!View)
        return E_POINTER;
    try
    {
        return rt::MakeAs<wfc::IMapView<HSTRING, wdj::IJsonValue *>>(
            new (std::nothrow) rt::MapView<HSTRING, wdj::IJsonValue *>(m_State), View);
    }
    catch (...)
    {
        *View = nullptr;
        return E_OUTOFMEMORY;
    }
}

STDMETHODIMP
JsonObject::Insert(
    HSTRING Key,
    wdj::IJsonValue *Value,
    boolean *Replaced)
{
    bool Existed;

    if (!Replaced)
        return E_POINTER;
    if (!Value)
        return E_INVALIDARG;

    const HRESULT Status = Put(Key, Value, &Existed);
    *Replaced = Existed;
    return Status;
}

/* Removing a name that is not there succeeds */
STDMETHODIMP
JsonObject::Remove(
    HSTRING Key)
{
    const std::wstring_view Name = rt::View(Key);

    std::scoped_lock Lock(m_State->Lock);
    if (!m_State->Table.Erase(Key))
        return S_OK;
    m_State->Version++;

    for (auto Entry = m_Names.begin(); Entry != m_Names.end(); ++Entry)
    {
        if (Entry->View() == Name)
        {
            m_Names.erase(Entry);
            break;
        }
    }
    return S_OK;
}

STDMETHODIMP
JsonObject::Clear()
{
    std::scoped_lock Lock(m_State->Lock);
    m_State->Table.Reset();
    m_Names.clear();
    m_State->Version++;
    return S_OK;
}

/* Iteration follows the hash table, not the order Stringify writes */
STDMETHODIMP
JsonObject::First(
    wfc::IIterator<JsonPair *> **Iterator)
{
    if (!Iterator)
        return E_POINTER;
    try
    {
        return rt::MakeAs<wfc::IIterator<JsonPair *>>(
            new (std::nothrow) rt::MapIterator<HSTRING, wdj::IJsonValue *>(rt::MapCursor<HSTRING, wdj::IJsonValue *>(m_State)),
            Iterator);
    }
    catch (...)
    {
        *Iterator = nullptr;
        return E_OUTOFMEMORY;
    }
}

/* Members go out in the order their names were first added */
STDMETHODIMP
JsonObject::Write(
    UINT32 Depth,
    JsonText &Out)
{
    std::vector<std::pair<rt::String, rt::ComPtr<wdj::IJsonValue>>> Members;

    if (Depth >= JsonDepthLimit)
        return JsonTooDeep;

    /* Copy the members out first; a value may be this object again */
    try
    {
        std::scoped_lock Lock(m_State->Lock);
        Members.resize(m_Names.size());
        for (size_t Index = 0; Index < m_Names.size(); Index++)
        {
            auto *Found = m_State->Table.Find(m_Names[Index].Get());
            if (!Found)
                return E_BOUNDS;
            Members[Index].first = m_Names[Index];
            const HRESULT Status = Found->Entry.Value.CopyOut(Members[Index].second.Put());
            if (FAILED(Status))
                return Status;
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    HRESULT Status = Out.Put(L'{');
    for (size_t Index = 0; SUCCEEDED(Status) && Index < Members.size(); Index++)
    {
        if (Index)
            Status = Out.Put(L',');
        if (SUCCEEDED(Status))
            Status = JsonWriteString(Members[Index].first.View(), Out);
        if (SUCCEEDED(Status))
            Status = Out.Put(L':');
        if (SUCCEEDED(Status))
            Status = JsonWriteValue(Depth + 1, Members[Index].second.Get(), Out);
    }
    if (SUCCEEDED(Status))
        Status = Out.Put(L'}');
    return Status;
}

namespace
{
    /* Parses a whole input as one object; a missing input is not valid JSON */
    HRESULT
    ParseObject(
        _In_opt_ HSTRING Input,
        _Out_ rt::ComPtr<JsonObject> &Result)
    {
        Result = JsonNew<JsonObject>();
        if (!Result)
            return E_OUTOFMEMORY;
        if (!Input)
            return WEB_E_INVALID_JSON_STRING;

        try
        {
            JsonReader Reader(rt::View(Input));
            return Reader.ReadObject(0, *Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    class JsonObjectFactory final : public rt::ActivationFactory<JsonObjectFactory, wdj::IJsonObjectStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonObject"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            rt::ComPtr<JsonObject> Created = JsonNew<JsonObject>();
            if (!Created)
                return E_OUTOFMEMORY;
            *Instance = Created->Identity();
            (*Instance)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        Parse(
            HSTRING Input,
            wdj::IJsonObject **Value) override
        {
            rt::ComPtr<JsonObject> Parsed;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const HRESULT Status = ParseObject(Input, Parsed);
            if (FAILED(Status))
                return Status;
            *Value = Parsed.Detach();
            return S_OK;
        }

        /* Bad JSON text gives an empty object and false; other failures are returned */
        STDMETHODIMP
        TryParse(
            HSTRING Input,
            wdj::IJsonObject **Result,
            boolean *Succeeded) override
        {
            rt::ComPtr<JsonObject> Parsed;

            if (!Result || !Succeeded)
                return E_POINTER;
            *Result = nullptr;
            *Succeeded = FALSE;

            const HRESULT Status = ParseObject(Input, Parsed);
            if (Status == WEB_E_INVALID_JSON_STRING)
            {
                Parsed = JsonNew<JsonObject>();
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
JsonCreateObjectFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<JsonObjectFactory>(Factory);
}
