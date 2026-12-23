/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of windows.web.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.data.json.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/collections.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wdj = ABI::Windows::Data::Json;

using JsonPair = wfc::IKeyValuePair<HSTRING, wdj::IJsonValue *>;

namespace rt
{
    template <>
    struct InterfaceName<JsonPair>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>";
    };

    template <>
    struct InterfaceName<wfc::IIterator<JsonPair *>>
    {
        static constexpr const wchar_t *Value =
            L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>>";
    };

    template <>
    struct InterfaceName<wfc::IIterable<JsonPair *>>
    {
        static constexpr const wchar_t *Value =
            L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>>";
    };

    template <>
    struct InterfaceName<wfc::IMapView<HSTRING, wdj::IJsonValue *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IMapView`2<String, Windows.Data.Json.IJsonValue>";
    };
}

/* Nesting the reader and the writer accept before giving up */
inline constexpr UINT32 JsonDepthLimit = 1024;

/* HRESULT_FROM_WIN32(ERROR_IMPLEMENTATION_LIMIT) */
inline constexpr HRESULT JsonTooDeep = static_cast<HRESULT>(0x8007050C);

/* Text being built by Stringify; every append reports running out of memory */
class JsonText
{
public:
    HRESULT
    Put(
        _In_ wchar_t Unit) noexcept;

    HRESULT
    Put(
        _In_ std::wstring_view Text) noexcept;

    HRESULT
    Detach(
        _Out_ HSTRING *Out) noexcept;

private:
    std::wstring m_Text;
};

/* Answered only by the module's own values so the writer can reach their contents */
struct __declspec(uuid("678ea6fd-29ae-4415-9f9b-429ab2f25bd7")) __declspec(novtable) IJsonSource : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Write(UINT32 Depth, JsonText &Out) = 0;
};

/* Builds an object, reporting a throwing constructor as running out of memory */
template <class T>
rt::ComPtr<T>
JsonNew() noexcept
{
    try
    {
        return rt::Adopt(new (std::nothrow) T());
    }
    catch (...)
    {
        return nullptr;
    }
}

using JsonMapState = rt::MapState<HSTRING, wdj::IJsonValue *>;

class JsonObject final
    : public rt::Object<JsonObject,
                        wdj::IJsonObject,
                        wdj::IJsonObjectWithDefaultValues,
                        wfc::IMap<HSTRING, wdj::IJsonValue *>,
                        wfc::IIterable<JsonPair *>,
                        wdj::IJsonValue,
                        wf::IStringable,
                        rt::Cloaked<IJsonSource>>
{
public:
    static constexpr ULONG WeakReferenceSlot = 1;
    static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonObject"; }

    JsonObject();

    /* Adds or replaces a member; a new name goes to the end of the order Stringify writes */
    HRESULT
    Put(
        _In_opt_ HSTRING Name,
        _In_ wdj::IJsonValue *Value,
        _Out_ bool *Replaced) noexcept;

    /* IJsonValue */
    STDMETHODIMP get_ValueType(wdj::JsonValueType *Type) override;
    STDMETHODIMP Stringify(HSTRING *Text) override;
    STDMETHODIMP GetString(HSTRING *Value) override;
    STDMETHODIMP GetNumber(DOUBLE *Value) override;
    STDMETHODIMP GetBoolean(boolean *Value) override;
    STDMETHODIMP GetArray(wdj::IJsonArray **Value) override;
    STDMETHODIMP GetObject(wdj::IJsonObject **Value) override;

    /* IJsonObject */
    STDMETHODIMP GetNamedValue(HSTRING Name, wdj::IJsonValue **Value) override;
    STDMETHODIMP SetNamedValue(HSTRING Name, wdj::IJsonValue *Value) override;
    STDMETHODIMP GetNamedObject(HSTRING Name, wdj::IJsonObject **Value) override;
    STDMETHODIMP GetNamedArray(HSTRING Name, wdj::IJsonArray **Value) override;
    STDMETHODIMP GetNamedString(HSTRING Name, HSTRING *Value) override;
    STDMETHODIMP GetNamedNumber(HSTRING Name, DOUBLE *Value) override;
    STDMETHODIMP GetNamedBoolean(HSTRING Name, boolean *Value) override;

    /* IJsonObjectWithDefaultValues */
    STDMETHODIMP GetNamedValueOrDefault(HSTRING Name, wdj::IJsonValue *Fallback, wdj::IJsonValue **Value) override;
    STDMETHODIMP GetNamedObjectOrDefault(HSTRING Name, wdj::IJsonObject *Fallback, wdj::IJsonObject **Value) override;
    STDMETHODIMP GetNamedStringOrDefault(HSTRING Name, HSTRING Fallback, HSTRING *Value) override;
    STDMETHODIMP GetNamedArrayOrDefault(HSTRING Name, wdj::IJsonArray *Fallback, wdj::IJsonArray **Value) override;
    STDMETHODIMP GetNamedNumberOrDefault(HSTRING Name, DOUBLE Fallback, DOUBLE *Value) override;
    STDMETHODIMP GetNamedBooleanOrDefault(HSTRING Name, boolean Fallback, boolean *Value) override;

    /* IMap */
    STDMETHODIMP Lookup(HSTRING Key, wdj::IJsonValue **Value) override;
    STDMETHODIMP get_Size(UINT32 *Size) override;
    STDMETHODIMP HasKey(HSTRING Key, boolean *Found) override;
    STDMETHODIMP GetView(wfc::IMapView<HSTRING, wdj::IJsonValue *> **View) override;
    STDMETHODIMP Insert(HSTRING Key, wdj::IJsonValue *Value, boolean *Replaced) override;
    STDMETHODIMP Remove(HSTRING Key) override;
    STDMETHODIMP Clear() override;

    /* IIterable */
    STDMETHODIMP First(wfc::IIterator<JsonPair *> **Iterator) override;

    /* IStringable */
    STDMETHODIMP ToString(HSTRING *Text) override;

    /* IJsonSource */
    STDMETHODIMP Write(UINT32 Depth, JsonText &Out) override;

private:
    HRESULT
    Find(
        _In_opt_ HSTRING Name,
        _Out_ rt::ComPtr<wdj::IJsonValue> &Value) noexcept;

    std::shared_ptr<JsonMapState> m_State;
    /* Member names in the order they were first added, guarded by the map lock */
    std::vector<rt::String> m_Names;
};

/* Items of a JsonArray, shared with its views and iterators */
struct JsonItems
{
    std::mutex Lock;
    std::vector<rt::ValueSlot<wdj::IJsonValue *>> Items;
    ULONG Version = 0;
};

class JsonArray final
    : public rt::Object<JsonArray,
                        wdj::IJsonArray,
                        wfc::IVector<wdj::IJsonValue *>,
                        wfc::IIterable<wdj::IJsonValue *>,
                        wdj::IJsonValue,
                        wf::IStringable,
                        rt::Cloaked<IJsonSource>>
{
public:
    static constexpr ULONG WeakReferenceSlot = 1;
    static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonArray"; }

    JsonArray();

    /* IJsonValue */
    STDMETHODIMP get_ValueType(wdj::JsonValueType *Type) override;
    STDMETHODIMP Stringify(HSTRING *Text) override;
    STDMETHODIMP GetString(HSTRING *Value) override;
    STDMETHODIMP GetNumber(DOUBLE *Value) override;
    STDMETHODIMP GetBoolean(boolean *Value) override;
    STDMETHODIMP GetArray(wdj::IJsonArray **Value) override;
    STDMETHODIMP GetObject(wdj::IJsonObject **Value) override;

    /* IJsonArray */
    STDMETHODIMP GetObjectAt(UINT32 Index, wdj::IJsonObject **Value) override;
    STDMETHODIMP GetArrayAt(UINT32 Index, wdj::IJsonArray **Value) override;
    STDMETHODIMP GetStringAt(UINT32 Index, HSTRING *Value) override;
    STDMETHODIMP GetNumberAt(UINT32 Index, DOUBLE *Value) override;
    STDMETHODIMP GetBooleanAt(UINT32 Index, boolean *Value) override;

    /* IVector */
    STDMETHODIMP GetAt(UINT32 Index, wdj::IJsonValue **Item) override;
    STDMETHODIMP get_Size(UINT32 *Size) override;
    STDMETHODIMP GetView(wfc::IVectorView<wdj::IJsonValue *> **View) override;
    STDMETHODIMP IndexOf(wdj::IJsonValue *Item, UINT32 *Index, boolean *Found) override;
    STDMETHODIMP SetAt(UINT32 Index, wdj::IJsonValue *Item) override;
    STDMETHODIMP InsertAt(UINT32 Index, wdj::IJsonValue *Item) override;
    STDMETHODIMP RemoveAt(UINT32 Index) override;
    STDMETHODIMP Append(wdj::IJsonValue *Item) override;
    STDMETHODIMP RemoveAtEnd() override;
    STDMETHODIMP Clear() override;
    STDMETHODIMP GetMany(UINT32 Start, UINT32 Capacity, wdj::IJsonValue **Items, UINT32 *Actual) override;
    STDMETHODIMP ReplaceAll(UINT32 Count, wdj::IJsonValue **Items) override;

    /* IIterable */
    STDMETHODIMP First(wfc::IIterator<wdj::IJsonValue *> **Iterator) override;

    /* IStringable */
    STDMETHODIMP ToString(HSTRING *Text) override;

    /* IJsonSource */
    STDMETHODIMP Write(UINT32 Depth, JsonText &Out) override;

private:
    std::shared_ptr<JsonItems> m_Items;
};

class JsonValue final : public rt::Object<JsonValue, wdj::IJsonValue, wf::IStringable, rt::Cloaked<IJsonSource>>
{
public:
    static constexpr ULONG WeakReferenceSlot = 1;
    static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonValue"; }

    void
    SetBoolean(
        _In_ bool Value) noexcept;

    void
    SetNumber(
        _In_ double Value) noexcept;

    HRESULT
    SetString(
        _In_opt_ HSTRING Value) noexcept;

    HRESULT
    SetString(
        _In_ std::wstring_view Value) noexcept;

    void
    SetArray(
        _In_ JsonArray *Value) noexcept;

    void
    SetObject(
        _In_ JsonObject *Value) noexcept;

    /* IJsonValue */
    STDMETHODIMP get_ValueType(wdj::JsonValueType *Type) override;
    STDMETHODIMP Stringify(HSTRING *Text) override;
    STDMETHODIMP GetString(HSTRING *Value) override;
    STDMETHODIMP GetNumber(DOUBLE *Value) override;
    STDMETHODIMP GetBoolean(boolean *Value) override;
    STDMETHODIMP GetArray(wdj::IJsonArray **Value) override;
    STDMETHODIMP GetObject(wdj::IJsonObject **Value) override;

    /* IStringable */
    STDMETHODIMP ToString(HSTRING *Text) override;

    /* IJsonSource */
    STDMETHODIMP Write(UINT32 Depth, JsonText &Out) override;

private:
    wdj::JsonValueType m_Type = wdj::JsonValueType_Null;
    bool m_Boolean = false;
    double m_Number = 0.0;
    rt::String m_String;
    rt::ComPtr<JsonArray> m_Array;
    rt::ComPtr<JsonObject> m_Object;
};

/* Parser over one input string; Depth counts the values and containers entered so far */
class JsonReader
{
public:
    explicit JsonReader(
        _In_ std::wstring_view Text) noexcept : m_Text(Text)
    {
    }

    HRESULT
    ReadValue(
        _In_ UINT32 Depth,
        _Inout_ JsonValue &Target);

    HRESULT
    ReadArray(
        _In_ UINT32 Depth,
        _Inout_ JsonArray &Target);

    HRESULT
    ReadObject(
        _In_ UINT32 Depth,
        _Inout_ JsonObject &Target);

private:
    bool AtEnd() const noexcept { return m_Next >= m_Text.size(); }

    void SkipBlanks() noexcept;

    HRESULT
    ExpectEnd(
        _In_ UINT32 Depth) noexcept;

    HRESULT
    ReadString(
        _Out_ std::wstring &Text);

    HRESULT
    ReadWord(
        _In_ std::wstring_view Word) noexcept;

    HRESULT
    ReadNumber(
        _Out_ double *Value);

    std::wstring_view m_Text;
    size_t m_Next = 0;
};

HRESULT
JsonWriteString(
    _In_ std::wstring_view Text,
    _Inout_ JsonText &Out) noexcept;

HRESULT
JsonWriteNumber(
    _In_ double Value,
    _Inout_ JsonText &Out) noexcept;

/* Writes a member or element held as an interface, which may come from outside the module */
HRESULT
JsonWriteValue(
    _In_ UINT32 Depth,
    _In_ wdj::IJsonValue *Value,
    _Inout_ JsonText &Out) noexcept;

/* Stringify of a whole value, starting at depth 0 */
HRESULT
JsonStringify(
    _In_ IJsonSource *Source,
    _Out_ HSTRING *Out) noexcept;

HRESULT
JsonCreateValueFactory(
    _Outptr_ IActivationFactory **Factory);

HRESULT
JsonCreateObjectFactory(
    _Outptr_ IActivationFactory **Factory);

HRESULT
JsonCreateArrayFactory(
    _Outptr_ IActivationFactory **Factory);

HRESULT
JsonCreateErrorFactory(
    _Outptr_ IActivationFactory **Factory);
