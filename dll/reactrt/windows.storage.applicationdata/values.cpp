/*
 * PROJECT:     ReactOS Windows Storage Application Data
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Settings values, their stored form, and ApplicationDataCompositeValue
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationdata.hpp"

/* Marks a composite value so a settings container stores it as one */
struct __declspec(uuid("5b1f0a64-4c1e-4f37-9a2d-7c3e8b6f12d4")) __declspec(novtable) IAdCompositeValue : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetEntries(std::vector<std::pair<std::wstring, rt::ComPtr<IInspectable>>> *Entries) = 0;
};

namespace
{
    /* Array property types are stored with this taken off, scalars as their property type */
    constexpr DWORD ArrayTypeShift = 1005;

    /* HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH), for values settings cannot hold */
    constexpr HRESULT TypeMismatch = HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH);

    template <class T>
    using ScalarGetter = HRESULT (STDMETHODCALLTYPE wf::IPropertyValue::*)(T *);

    template <class T>
    using ArrayGetter = HRESULT (STDMETHODCALLTYPE wf::IPropertyValue::*)(UINT32 *, T **);

    template <class T>
    using ScalarMaker = HRESULT (STDMETHODCALLTYPE wf::IPropertyValueStatics::*)(T, IInspectable **);

    template <class T>
    using ArrayMaker = HRESULT (STDMETHODCALLTYPE wf::IPropertyValueStatics::*)(UINT32, T *, IInspectable **);

    template <class T>
    HRESULT
    ReadScalar(
        _In_ wf::IPropertyValue *Value,
        _In_ ScalarGetter<T> Getter,
        _Out_ AdValue *Stored)
    {
        T Item{};
        const HRESULT Status = (Value->*Getter)(&Item);
        if (FAILED(Status))
            return Status;
        const BYTE *Start = reinterpret_cast<const BYTE *>(&Item);
        Stored->Data.assign(Start, Start + sizeof(Item));
        return S_OK;
    }

    template <class T>
    HRESULT
    ReadArray(
        _In_ wf::IPropertyValue *Value,
        _In_ ArrayGetter<T> Getter,
        _Out_ AdValue *Stored)
    {
        UINT32 Count = 0;
        T *Items = nullptr;
        const HRESULT Status = (Value->*Getter)(&Count, &Items);
        if (FAILED(Status))
            return Status;
        const BYTE *Start = reinterpret_cast<const BYTE *>(Items);
        Stored->Data.assign(Start, Start + static_cast<size_t>(Count) * sizeof(T));
        CoTaskMemFree(Items);
        return S_OK;
    }

    /* Strings keep their terminator; a string array is its strings one after the other */
    HRESULT
    ReadString(
        _In_ wf::IPropertyValue *Value,
        _Out_ AdValue *Stored)
    {
        rt::String Text;
        const HRESULT Status = Value->GetString(Text.Put());
        if (FAILED(Status))
            return Status;
        const std::wstring_view View = Text.View();
        const BYTE *Start = reinterpret_cast<const BYTE *>(View.data());
        Stored->Data.assign(Start, Start + View.size() * sizeof(WCHAR));
        Stored->Data.insert(Stored->Data.end(), sizeof(WCHAR), 0);
        return S_OK;
    }

    HRESULT
    ReadStringArray(
        _In_ wf::IPropertyValue *Value,
        _Out_ AdValue *Stored)
    {
        UINT32 Count = 0;
        HSTRING *Items = nullptr;
        const HRESULT Status = Value->GetStringArray(&Count, &Items);
        if (FAILED(Status))
            return Status;
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            UINT32 Length = 0;
            PCWSTR Raw = WindowsGetStringRawBuffer(Items[Index], &Length);
            const BYTE *Start = reinterpret_cast<const BYTE *>(Raw);
            Stored->Data.insert(Stored->Data.end(), Start, Start + static_cast<size_t>(Length) * sizeof(WCHAR));
            Stored->Data.insert(Stored->Data.end(), sizeof(WCHAR), 0);
            WindowsDeleteString(Items[Index]);
        }
        CoTaskMemFree(Items);
        return S_OK;
    }

    template <class T>
    HRESULT
    MakeScalar(
        _In_ wf::IPropertyValueStatics *Statics,
        _In_ ScalarMaker<T> Maker,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ UINT32 Size,
        _Outptr_ IInspectable **Value)
    {
        T Item{};
        if (Size != sizeof(Item))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        memcpy(&Item, Data, sizeof(Item));
        return (Statics->*Maker)(Item, Value);
    }

    template <class T>
    HRESULT
    MakeArray(
        _In_ wf::IPropertyValueStatics *Statics,
        _In_ ArrayMaker<T> Maker,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ UINT32 Size,
        _Outptr_ IInspectable **Value)
    {
        if (Size % sizeof(T))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        std::vector<T> Items(Size / sizeof(T));
        if (!Items.empty())
            memcpy(Items.data(), Data, Size);
        return (Statics->*Maker)(static_cast<UINT32>(Items.size()), Items.data(), Value);
    }

    HRESULT
    MakeString(
        _In_ wf::IPropertyValueStatics *Statics,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ UINT32 Size,
        _Outptr_ IInspectable **Value)
    {
        rt::String Text;
        const PCWSTR Chars = reinterpret_cast<PCWSTR>(Data);
        const size_t Count = Size / sizeof(WCHAR);
        const HRESULT Status = Text.Set(std::wstring_view(Chars, wcsnlen(Chars, Count)));
        if (FAILED(Status))
            return Status;
        return Statics->CreateString(Text.Get(), Value);
    }

    HRESULT
    MakeStringArray(
        _In_ wf::IPropertyValueStatics *Statics,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ UINT32 Size,
        _Outptr_ IInspectable **Value)
    {
        std::vector<rt::String> Texts;
        std::vector<HSTRING> Handles;
        const PCWSTR Chars = reinterpret_cast<PCWSTR>(Data);
        const size_t Count = Size / sizeof(WCHAR);
        size_t Start = 0;

        for (size_t Index = 0; Index < Count; Index++)
        {
            if (Chars[Index])
                continue;
            Texts.emplace_back();
            const HRESULT Status = Texts.back().Set(std::wstring_view(Chars + Start, Index - Start));
            if (FAILED(Status))
                return Status;
            Start = Index + 1;
        }
        for (auto &Text : Texts)
            Handles.push_back(Text.Get());
        return Statics->CreateStringArray(static_cast<UINT32>(Handles.size()), Handles.data(), Value);
    }

    HRESULT
    GetStatics(
        _Out_ rt::ComPtr<wf::IPropertyValueStatics> *Statics)
    {
        rt::StringReference ClassId(L"Windows.Foundation.PropertyValue");
        return RoGetActivationFactory(ClassId.Get(), __uuidof(wf::IPropertyValueStatics), Statics->PutVoid());
    }

    /*
     * The map behind ApplicationDataCompositeValue. Only values a settings container can store
     * are let in, as Windows does.
     */
    class CompositeValue final : public rt::Object<CompositeValue, wfc::IPropertySet, wfc::IObservableMap<HSTRING, IInspectable *>,
                                                   wfc::IMap<HSTRING, IInspectable *>, wfc::IIterable<AdPair *>, rt::Cloaked<IAdCompositeValue>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.ApplicationDataCompositeValue"; }

        STDMETHODIMP
        Lookup(
            HSTRING Key,
            IInspectable **Value) override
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
            wfc::IMapView<HSTRING, IInspectable *> **View) override
        {
            return m_Map.GetView(View);
        }

        STDMETHODIMP
        Insert(
            HSTRING Key,
            IInspectable *Value,
            boolean *Replaced) override
        {
            AdValue Stored;

            if (!Replaced)
                return E_INVALIDARG;
            *Replaced = FALSE;

            /* A null value takes the key out and reports no replacement */
            if (!Value)
            {
                boolean Found = FALSE;
                HRESULT Status = m_Map.HasKey(Key, &Found);
                if (SUCCEEDED(Status) && Found)
                    Status = m_Map.Remove(this, Key);
                return Status;
            }

            const HRESULT Status = AdEncodeValue(Value, &Stored);
            if (FAILED(Status))
                return Status;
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
            wfc::IIterator<AdPair *> **Iterator) override
        {
            return m_Map.First(Iterator);
        }

        STDMETHODIMP
        add_MapChanged(
            wfc::IMapChangedEventHandler<HSTRING, IInspectable *> *Handler,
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

        STDMETHODIMP
        GetEntries(
            std::vector<std::pair<std::wstring, rt::ComPtr<IInspectable>>> *Entries) override
        {
            rt::ComPtr<wfc::IIterator<AdPair *>> Cursor;
            boolean HasCurrent = FALSE;

            HRESULT Status = m_Map.First(Cursor.Put());
            if (SUCCEEDED(Status))
                Status = Cursor->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent)
            {
                rt::ComPtr<AdPair> Pair;
                rt::String Key;
                rt::ComPtr<IInspectable> Value;
                Status = Cursor->get_Current(Pair.Put());
                if (SUCCEEDED(Status))
                    Status = Pair->get_Key(Key.Put());
                if (SUCCEEDED(Status))
                    Status = Pair->get_Value(Value.Put());
                if (FAILED(Status))
                    break;
                try
                {
                    Entries->emplace_back(std::wstring(Key.View()), Value);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                Status = Cursor->MoveNext(&HasCurrent);
            }
            return Status;
        }

    private:
        rt::ObservableMap<HSTRING, IInspectable *> m_Map;
    };

    class CompositeValueFactory final : public rt::ActivationFactory<CompositeValueFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.ApplicationDataCompositeValue"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return rt::MakeAs<IInspectable>(new (std::nothrow) CompositeValue(), Instance);
        }
    };
}

HRESULT
AdLastError(VOID) noexcept
{
    const DWORD Error = GetLastError();
    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

HRESULT
AdEncodeValue(
    _In_ IInspectable *Value,
    _Out_ AdValue *Stored) noexcept
{
    rt::ComPtr<wf::IPropertyValue> Property;
    wf::PropertyType Type = wf::PropertyType_Empty;

    Stored->Type = 0;
    Stored->Data.clear();
    if (!Value || AdIsComposite(Value))
        return E_INVALIDARG;

    HRESULT Status = Value->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid());
    if (Status == E_NOINTERFACE)
        return TypeMismatch;
    if (SUCCEEDED(Status))
        Status = Property->get_Type(&Type);
    if (FAILED(Status))
        return Status;

    try
    {
        wf::IPropertyValue *P = Property.Get();
        switch (Type)
        {
            case wf::PropertyType_Empty: return E_UNEXPECTED;
            case wf::PropertyType_UInt8: Status = ReadScalar<BYTE>(P, &wf::IPropertyValue::GetUInt8, Stored); break;
            case wf::PropertyType_Int16: Status = ReadScalar<INT16>(P, &wf::IPropertyValue::GetInt16, Stored); break;
            case wf::PropertyType_UInt16: Status = ReadScalar<UINT16>(P, &wf::IPropertyValue::GetUInt16, Stored); break;
            case wf::PropertyType_Int32: Status = ReadScalar<INT32>(P, &wf::IPropertyValue::GetInt32, Stored); break;
            case wf::PropertyType_UInt32: Status = ReadScalar<UINT32>(P, &wf::IPropertyValue::GetUInt32, Stored); break;
            case wf::PropertyType_Int64: Status = ReadScalar<INT64>(P, &wf::IPropertyValue::GetInt64, Stored); break;
            case wf::PropertyType_UInt64: Status = ReadScalar<UINT64>(P, &wf::IPropertyValue::GetUInt64, Stored); break;
            case wf::PropertyType_Single: Status = ReadScalar<FLOAT>(P, &wf::IPropertyValue::GetSingle, Stored); break;
            case wf::PropertyType_Double: Status = ReadScalar<DOUBLE>(P, &wf::IPropertyValue::GetDouble, Stored); break;
            case wf::PropertyType_Char16: Status = ReadScalar<WCHAR>(P, &wf::IPropertyValue::GetChar16, Stored); break;
            case wf::PropertyType_Boolean: Status = ReadScalar<boolean>(P, &wf::IPropertyValue::GetBoolean, Stored); break;
            case wf::PropertyType_String: Status = ReadString(P, Stored); break;
            case wf::PropertyType_DateTime: Status = ReadScalar<wf::DateTime>(P, &wf::IPropertyValue::GetDateTime, Stored); break;
            case wf::PropertyType_TimeSpan: Status = ReadScalar<wf::TimeSpan>(P, &wf::IPropertyValue::GetTimeSpan, Stored); break;
            case wf::PropertyType_Guid: Status = ReadScalar<GUID>(P, &wf::IPropertyValue::GetGuid, Stored); break;
            case wf::PropertyType_Point: Status = ReadScalar<wf::Point>(P, &wf::IPropertyValue::GetPoint, Stored); break;
            case wf::PropertyType_Size: Status = ReadScalar<wf::Size>(P, &wf::IPropertyValue::GetSize, Stored); break;
            case wf::PropertyType_Rect: Status = ReadScalar<wf::Rect>(P, &wf::IPropertyValue::GetRect, Stored); break;
            case wf::PropertyType_UInt8Array: Status = ReadArray<BYTE>(P, &wf::IPropertyValue::GetUInt8Array, Stored); break;
            case wf::PropertyType_Int16Array: Status = ReadArray<INT16>(P, &wf::IPropertyValue::GetInt16Array, Stored); break;
            case wf::PropertyType_UInt16Array: Status = ReadArray<UINT16>(P, &wf::IPropertyValue::GetUInt16Array, Stored); break;
            case wf::PropertyType_Int32Array: Status = ReadArray<INT32>(P, &wf::IPropertyValue::GetInt32Array, Stored); break;
            case wf::PropertyType_UInt32Array: Status = ReadArray<UINT32>(P, &wf::IPropertyValue::GetUInt32Array, Stored); break;
            case wf::PropertyType_Int64Array: Status = ReadArray<INT64>(P, &wf::IPropertyValue::GetInt64Array, Stored); break;
            case wf::PropertyType_UInt64Array: Status = ReadArray<UINT64>(P, &wf::IPropertyValue::GetUInt64Array, Stored); break;
            case wf::PropertyType_SingleArray: Status = ReadArray<FLOAT>(P, &wf::IPropertyValue::GetSingleArray, Stored); break;
            case wf::PropertyType_DoubleArray: Status = ReadArray<DOUBLE>(P, &wf::IPropertyValue::GetDoubleArray, Stored); break;
            case wf::PropertyType_Char16Array: Status = ReadArray<WCHAR>(P, &wf::IPropertyValue::GetChar16Array, Stored); break;
            case wf::PropertyType_BooleanArray: Status = ReadArray<boolean>(P, &wf::IPropertyValue::GetBooleanArray, Stored); break;
            case wf::PropertyType_StringArray: Status = ReadStringArray(P, Stored); break;
            case wf::PropertyType_DateTimeArray: Status = ReadArray<wf::DateTime>(P, &wf::IPropertyValue::GetDateTimeArray, Stored); break;
            case wf::PropertyType_TimeSpanArray: Status = ReadArray<wf::TimeSpan>(P, &wf::IPropertyValue::GetTimeSpanArray, Stored); break;
            case wf::PropertyType_GuidArray: Status = ReadArray<GUID>(P, &wf::IPropertyValue::GetGuidArray, Stored); break;
            case wf::PropertyType_PointArray: Status = ReadArray<wf::Point>(P, &wf::IPropertyValue::GetPointArray, Stored); break;
            case wf::PropertyType_SizeArray: Status = ReadArray<wf::Size>(P, &wf::IPropertyValue::GetSizeArray, Stored); break;
            case wf::PropertyType_RectArray: Status = ReadArray<wf::Rect>(P, &wf::IPropertyValue::GetRectArray, Stored); break;
            default: return TypeMismatch;
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    if (FAILED(Status))
        return Status;

    const DWORD Raw = static_cast<DWORD>(Type);
    Stored->Type = Raw > ArrayTypeShift ? Raw - ArrayTypeShift : Raw;
    return S_OK;
}

HRESULT
AdDecodeValue(
    _In_ DWORD Type,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ UINT32 Size,
    _Outptr_ IInspectable **Value) noexcept
{
    rt::ComPtr<wf::IPropertyValueStatics> Statics;

    *Value = nullptr;
    HRESULT Status = GetStatics(&Statics);
    if (FAILED(Status))
        return Status;

    try
    {
        wf::IPropertyValueStatics *S = Statics.Get();
        using St = wf::IPropertyValueStatics;
        const DWORD Property = Type > 19 ? Type + ArrayTypeShift : Type;
        switch (static_cast<wf::PropertyType>(Property))
        {
            case wf::PropertyType_UInt8: return MakeScalar<BYTE>(S, &St::CreateUInt8, Data, Size, Value);
            case wf::PropertyType_Int16: return MakeScalar<INT16>(S, &St::CreateInt16, Data, Size, Value);
            case wf::PropertyType_UInt16: return MakeScalar<UINT16>(S, &St::CreateUInt16, Data, Size, Value);
            case wf::PropertyType_Int32: return MakeScalar<INT32>(S, &St::CreateInt32, Data, Size, Value);
            case wf::PropertyType_UInt32: return MakeScalar<UINT32>(S, &St::CreateUInt32, Data, Size, Value);
            case wf::PropertyType_Int64: return MakeScalar<INT64>(S, &St::CreateInt64, Data, Size, Value);
            case wf::PropertyType_UInt64: return MakeScalar<UINT64>(S, &St::CreateUInt64, Data, Size, Value);
            case wf::PropertyType_Single: return MakeScalar<FLOAT>(S, &St::CreateSingle, Data, Size, Value);
            case wf::PropertyType_Double: return MakeScalar<DOUBLE>(S, &St::CreateDouble, Data, Size, Value);
            case wf::PropertyType_Char16: return MakeScalar<WCHAR>(S, &St::CreateChar16, Data, Size, Value);
            case wf::PropertyType_Boolean: return MakeScalar<boolean>(S, &St::CreateBoolean, Data, Size, Value);
            case wf::PropertyType_String: return MakeString(S, Data, Size, Value);
            case wf::PropertyType_DateTime: return MakeScalar<wf::DateTime>(S, &St::CreateDateTime, Data, Size, Value);
            case wf::PropertyType_TimeSpan: return MakeScalar<wf::TimeSpan>(S, &St::CreateTimeSpan, Data, Size, Value);
            case wf::PropertyType_Guid: return MakeScalar<GUID>(S, &St::CreateGuid, Data, Size, Value);
            case wf::PropertyType_Point: return MakeScalar<wf::Point>(S, &St::CreatePoint, Data, Size, Value);
            case wf::PropertyType_Size: return MakeScalar<wf::Size>(S, &St::CreateSize, Data, Size, Value);
            case wf::PropertyType_Rect: return MakeScalar<wf::Rect>(S, &St::CreateRect, Data, Size, Value);
            case wf::PropertyType_UInt8Array: return MakeArray<BYTE>(S, &St::CreateUInt8Array, Data, Size, Value);
            case wf::PropertyType_Int16Array: return MakeArray<INT16>(S, &St::CreateInt16Array, Data, Size, Value);
            case wf::PropertyType_UInt16Array: return MakeArray<UINT16>(S, &St::CreateUInt16Array, Data, Size, Value);
            case wf::PropertyType_Int32Array: return MakeArray<INT32>(S, &St::CreateInt32Array, Data, Size, Value);
            case wf::PropertyType_UInt32Array: return MakeArray<UINT32>(S, &St::CreateUInt32Array, Data, Size, Value);
            case wf::PropertyType_Int64Array: return MakeArray<INT64>(S, &St::CreateInt64Array, Data, Size, Value);
            case wf::PropertyType_UInt64Array: return MakeArray<UINT64>(S, &St::CreateUInt64Array, Data, Size, Value);
            case wf::PropertyType_SingleArray: return MakeArray<FLOAT>(S, &St::CreateSingleArray, Data, Size, Value);
            case wf::PropertyType_DoubleArray: return MakeArray<DOUBLE>(S, &St::CreateDoubleArray, Data, Size, Value);
            case wf::PropertyType_Char16Array: return MakeArray<WCHAR>(S, &St::CreateChar16Array, Data, Size, Value);
            case wf::PropertyType_BooleanArray: return MakeArray<boolean>(S, &St::CreateBooleanArray, Data, Size, Value);
            case wf::PropertyType_StringArray: return MakeStringArray(S, Data, Size, Value);
            case wf::PropertyType_DateTimeArray: return MakeArray<wf::DateTime>(S, &St::CreateDateTimeArray, Data, Size, Value);
            case wf::PropertyType_TimeSpanArray: return MakeArray<wf::TimeSpan>(S, &St::CreateTimeSpanArray, Data, Size, Value);
            case wf::PropertyType_GuidArray: return MakeArray<GUID>(S, &St::CreateGuidArray, Data, Size, Value);
            case wf::PropertyType_PointArray: return MakeArray<wf::Point>(S, &St::CreatePointArray, Data, Size, Value);
            case wf::PropertyType_SizeArray: return MakeArray<wf::Size>(S, &St::CreateSizeArray, Data, Size, Value);
            case wf::PropertyType_RectArray: return MakeArray<wf::Rect>(S, &St::CreateRectArray, Data, Size, Value);
            default: return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
AdListItems(
    _In_ AD_CONTAINER Container,
    _In_opt_ AD_ATOM Atom,
    _In_ DWORD ItemType,
    _Out_ std::vector<std::wstring> *Names) noexcept
{
    UINT32 Length = 0;

    Names->clear();
    const BOOL Sized = Atom ? EnumerateStateAtomValues(Atom, nullptr, &Length) : EnumerateStateContainerItems(Container, ItemType, nullptr, &Length);
    if (!Sized)
    {
        const DWORD Error = GetLastError();
        if (Error == ERROR_NO_MORE_ITEMS)
            return S_OK;
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(Error);
    }
    if (!Length)
        return S_OK;

    try
    {
        /* Pointer aligned storage for the item chain */
        std::vector<ULONG_PTR> Buffer((Length + sizeof(ULONG_PTR) - 1) / sizeof(ULONG_PTR));
        PAD_ITEM Items = reinterpret_cast<PAD_ITEM>(Buffer.data());
        const BOOL Filled = Atom ? EnumerateStateAtomValues(Atom, Items, &Length) : EnumerateStateContainerItems(Container, ItemType, Items, &Length);
        if (!Filled)
            return GetLastError() == ERROR_NO_MORE_ITEMS ? S_OK : AdLastError();
        for (PAD_ITEM Item = Items; Item; Item = Item->Next)
        {
            if (Item->Name)
                Names->emplace_back(Item->Name);
        }
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

bool
AdIsComposite(
    _In_ IInspectable *Value) noexcept
{
    rt::ComPtr<IAdCompositeValue> Composite;
    return Value && SUCCEEDED(Value->QueryInterface(__uuidof(IAdCompositeValue), Composite.PutVoid()));
}

HRESULT
AdWriteComposite(
    _In_ AD_CONTAINER Container,
    _In_ PCWSTR Name,
    _In_ IInspectable *Value) noexcept
{
    rt::ComPtr<IAdCompositeValue> Composite;
    std::vector<std::pair<std::wstring, rt::ComPtr<IInspectable>>> Entries;

    HRESULT Status = Value->QueryInterface(__uuidof(IAdCompositeValue), Composite.PutVoid());
    if (SUCCEEDED(Status))
        Status = Composite->GetEntries(&Entries);
    if (FAILED(Status))
        return Status;

    AD_ATOM Atom = CreateStateAtom();
    if (!Atom)
        return AdLastError();

    for (const auto &Entry : Entries)
    {
        AdValue Stored;
        if (!Entry.second)
            continue;
        Status = AdEncodeValue(Entry.second.Get(), &Stored);
        if (FAILED(Status))
            break;
        if (!WriteStateAtomValue(Atom, Entry.first.c_str(), Stored.Type, Stored.Data.data(), static_cast<UINT32>(Stored.Data.size())))
        {
            Status = AdLastError();
            break;
        }
    }
    if (SUCCEEDED(Status) && !CommitStateAtom(Container, Name, Atom))
        Status = AdLastError();
    CloseStateAtom(Atom);
    return Status;
}

HRESULT
AdReadComposite(
    _In_ AD_CONTAINER Container,
    _In_ PCWSTR Name,
    _Outptr_ IInspectable **Value) noexcept
{
    std::vector<std::wstring> Names;

    *Value = nullptr;
    rt::ComPtr<CompositeValue> Composite = rt::Make<CompositeValue>();
    if (!Composite)
        return E_OUTOFMEMORY;

    AD_ATOM Atom = OpenStateAtom(Container, Name);
    if (!Atom)
        return AdLastError();

    HRESULT Status = AdListItems(Container, Atom, AdItemSetting, &Names);
    for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
    {
        DWORD Type = 0;
        UINT32 Length = 0;
        rt::ComPtr<IInspectable> Item;
        rt::String Key;
        boolean Replaced = FALSE;
        try
        {
            ReadStateAtomValue(Atom, Names[Index].c_str(), &Type, nullptr, &Length);
            std::vector<BYTE> Data(Length);
            if (!ReadStateAtomValue(Atom, Names[Index].c_str(), &Type, Length ? Data.data() : nullptr, &Length))
            {
                Status = AdLastError();
                break;
            }
            Status = AdDecodeValue(Type, Data.data(), Length, Item.Put());
        }
        catch (...)
        {
            Status = E_OUTOFMEMORY;
        }
        if (SUCCEEDED(Status))
            Status = Key.Set(Names[Index]);
        if (SUCCEEDED(Status))
            Status = Composite->Insert(Key.Get(), Item.Get(), &Replaced);
    }
    CloseStateAtom(Atom);
    if (FAILED(Status))
        return Status;
    *Value = static_cast<wfc::IPropertySet *>(Composite.Detach());
    return S_OK;
}

HRESULT
AdCreateCompositeValueFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CompositeValueFactory>(Factory);
}
