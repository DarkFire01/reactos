/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Json.JsonValue
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.hpp"

void
JsonValue::SetBoolean(
    _In_ bool Value) noexcept
{
    m_Type = wdj::JsonValueType_Boolean;
    m_Boolean = Value;
}

void
JsonValue::SetNumber(
    _In_ double Value) noexcept
{
    m_Type = wdj::JsonValueType_Number;
    m_Number = Value;
}

HRESULT
JsonValue::SetString(
    _In_opt_ HSTRING Value) noexcept
{
    m_Type = wdj::JsonValueType_String;
    return m_String.Duplicate(Value);
}

HRESULT
JsonValue::SetString(
    _In_ std::wstring_view Value) noexcept
{
    m_Type = wdj::JsonValueType_String;
    return m_String.Set(Value);
}

void
JsonValue::SetArray(
    _In_ JsonArray *Value) noexcept
{
    m_Type = wdj::JsonValueType_Array;
    m_Array = Value;
}

void
JsonValue::SetObject(
    _In_ JsonObject *Value) noexcept
{
    m_Type = wdj::JsonValueType_Object;
    m_Object = Value;
}

STDMETHODIMP
JsonValue::get_ValueType(
    wdj::JsonValueType *Type)
{
    if (!Type)
        return E_POINTER;
    *Type = m_Type;
    return S_OK;
}

STDMETHODIMP
JsonValue::Stringify(
    HSTRING *Text)
{
    if (!Text)
        return E_POINTER;
    return JsonStringify(this, Text);
}

STDMETHODIMP
JsonValue::ToString(
    HSTRING *Text)
{
    return Stringify(Text);
}

/* The scalar getters check the type before the out pointer */
STDMETHODIMP
JsonValue::GetString(
    HSTRING *Value)
{
    if (m_Type != wdj::JsonValueType_String)
        return E_ILLEGAL_METHOD_CALL;
    if (!Value)
        return E_POINTER;
    return m_String.CopyTo(Value);
}

STDMETHODIMP
JsonValue::GetNumber(
    DOUBLE *Value)
{
    if (m_Type != wdj::JsonValueType_Number)
        return E_ILLEGAL_METHOD_CALL;
    if (!Value)
        return E_POINTER;
    *Value = m_Number;
    return S_OK;
}

STDMETHODIMP
JsonValue::GetBoolean(
    boolean *Value)
{
    if (m_Type != wdj::JsonValueType_Boolean)
        return E_ILLEGAL_METHOD_CALL;
    if (!Value)
        return E_POINTER;
    *Value = m_Boolean;
    return S_OK;
}

/* The container getters check the out pointer first */
STDMETHODIMP
JsonValue::GetArray(
    wdj::IJsonArray **Value)
{
    if (!Value)
        return E_POINTER;
    if (m_Type != wdj::JsonValueType_Array)
        return E_ILLEGAL_METHOD_CALL;
    *Value = m_Array.Get();
    (*Value)->AddRef();
    return S_OK;
}

STDMETHODIMP
JsonValue::GetObject(
    wdj::IJsonObject **Value)
{
    if (!Value)
        return E_POINTER;
    if (m_Type != wdj::JsonValueType_Object)
        return E_ILLEGAL_METHOD_CALL;
    *Value = m_Object.Get();
    (*Value)->AddRef();
    return S_OK;
}

/* A nested container is written at the depth of the value that holds it */
STDMETHODIMP
JsonValue::Write(
    UINT32 Depth,
    JsonText &Out)
{
    switch (m_Type)
    {
        case wdj::JsonValueType_String:
            return JsonWriteString(m_String.View(), Out);
        case wdj::JsonValueType_Boolean:
            return Out.Put(m_Boolean ? std::wstring_view(L"true") : std::wstring_view(L"false"));
        case wdj::JsonValueType_Number:
            return JsonWriteNumber(m_Number, Out);
        case wdj::JsonValueType_Array:
            return m_Array->Write(Depth, Out);
        case wdj::JsonValueType_Object:
            return m_Object->Write(Depth, Out);
        default:
            return Out.Put(std::wstring_view(L"null"));
    }
}

namespace
{
    /* Parses a whole input as one value; a missing input is not valid JSON */
    HRESULT
    ParseValue(
        _In_opt_ HSTRING Input,
        _Out_ rt::ComPtr<JsonValue> &Result)
    {
        Result = JsonNew<JsonValue>();
        if (!Result)
            return E_OUTOFMEMORY;
        if (!Input)
            return WEB_E_INVALID_JSON_STRING;

        try
        {
            JsonReader Reader(rt::View(Input));
            return Reader.ReadValue(0, *Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT
    Hand(
        _In_ JsonValue *Value,
        _Out_ wdj::IJsonValue **Out)
    {
        *Out = Value;
        Value->AddRef();
        return S_OK;
    }

    class JsonValueFactory final
        : public rt::ActivationFactory<JsonValueFactory, wdj::IJsonValueStatics, wdj::IJsonValueStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonValue"; }

        /* Activation hands out a null value */
        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            rt::ComPtr<JsonValue> Created = JsonNew<JsonValue>();
            if (!Created)
                return E_OUTOFMEMORY;
            *Instance = Created->Identity();
            (*Instance)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        Parse(
            HSTRING Input,
            wdj::IJsonValue **Value) override
        {
            rt::ComPtr<JsonValue> Parsed;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const HRESULT Status = ParseValue(Input, Parsed);
            if (FAILED(Status))
                return Status;
            return Hand(Parsed.Get(), Value);
        }

        /* Bad JSON text gives a null value and false; other failures are returned */
        STDMETHODIMP
        TryParse(
            HSTRING Input,
            wdj::IJsonValue **Result,
            boolean *Succeeded) override
        {
            rt::ComPtr<JsonValue> Parsed;

            if (!Result || !Succeeded)
                return E_POINTER;
            *Result = nullptr;
            *Succeeded = FALSE;

            const HRESULT Status = ParseValue(Input, Parsed);
            if (Status == WEB_E_INVALID_JSON_STRING)
            {
                Parsed = JsonNew<JsonValue>();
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
            return Hand(Parsed.Get(), Result);
        }

        STDMETHODIMP
        CreateBooleanValue(
            boolean Input,
            wdj::IJsonValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            rt::ComPtr<JsonValue> Created = JsonNew<JsonValue>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->SetBoolean(Input != FALSE);
            return Hand(Created.Get(), Value);
        }

        /* NaN and infinities are accepted as they are */
        STDMETHODIMP
        CreateNumberValue(
            DOUBLE Input,
            wdj::IJsonValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            rt::ComPtr<JsonValue> Created = JsonNew<JsonValue>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->SetNumber(Input);
            return Hand(Created.Get(), Value);
        }

        STDMETHODIMP
        CreateStringValue(
            HSTRING Input,
            wdj::IJsonValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            rt::ComPtr<JsonValue> Created = JsonNew<JsonValue>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->SetString(Input);
            if (FAILED(Status))
                return Status;
            return Hand(Created.Get(), Value);
        }

        STDMETHODIMP
        CreateNullValue(
            wdj::IJsonValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            rt::ComPtr<JsonValue> Created = JsonNew<JsonValue>();
            if (!Created)
                return E_OUTOFMEMORY;
            return Hand(Created.Get(), Value);
        }
    };
}

HRESULT
JsonCreateValueFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<JsonValueFactory>(Factory);
}
