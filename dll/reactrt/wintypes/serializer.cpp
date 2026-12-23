/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     RoCreatePropertySetSerializer and what ValueSet accepts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

#include <propertysetstream.h>

namespace wss = ABI::Windows::Storage::Streams;
namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
using PT = wf::PropertyType;

/*
 * The format, all numbers in big endian: a UInt32 version (2), then for each entry in the set's own
 * order a key and a value. Every value starts with its UInt32 PropertyType; strings are a UInt32 UTF-8
 * byte count and the bytes, arrays a UInt32 element count and the elements, and a nested property set
 * is type Inspectable, the IPropertySet IID and a UInt32 length followed by a complete serialized set.
 */

namespace
{
    constexpr UINT32 FormatVersion = 2;

    HRESULT
    ValueStatics(
        rt::ComPtr<wf::IPropertyValueStatics> &Statics)
    {
        rt::ComPtr<IActivationFactory> Factory;
        const HRESULT Status = WtCreatePropertyValueFactory(Factory.Put());
        if (FAILED(Status))
            return Status;
        return Factory.As(Statics);
    }

    /* PropertyType of a value; objects that are not property values count as Inspectable */
    HRESULT
    KindOf(
        IInspectable *Value,
        rt::ComPtr<wf::IPropertyValue> &Property,
        PT *Kind)
    {
        const HRESULT Status = Value->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid());
        if (Status == E_NOINTERFACE)
        {
            *Kind = PT::PropertyType_Inspectable;
            return S_OK;
        }
        if (FAILED(Status))
            return Status;
        return Property->get_Type(Kind);
    }

    /* Frees what an IPropertyValue array getter handed out */
    template <class T>
    struct OwnedArray
    {
        UINT32 Count = 0;
        T *Items = nullptr;

        ~OwnedArray()
        {
            if constexpr (std::is_same_v<T, HSTRING>)
            {
                for (UINT32 Index = 0; Index < Count; Index++)
                    WindowsDeleteString(Items[Index]);
            }
            else if constexpr (std::is_same_v<T, IInspectable *>)
            {
                for (UINT32 Index = 0; Index < Count; Index++)
                {
                    if (Items[Index])
                        Items[Index]->Release();
                }
            }
            CoTaskMemFree(Items);
        }
    };

    class SetWriter
    {
    public:
        SetWriter(
            wss::IDataWriter *Writer,
            wf::IPropertyValueStatics *Statics,
            bool Marshaling) noexcept : m_Writer(Writer), m_Statics(Statics), m_Marshaling(Marshaling)
        {
        }

        HRESULT
        WriteEntries(
            IInspectable *Set)
        {
            rt::ComPtr<wfc::IIterable<wfc::IKeyValuePair<HSTRING, IInspectable *> *>> Entries;
            HRESULT Status = Set->QueryInterface(__uuidof(wfc::IIterable<wfc::IKeyValuePair<HSTRING, IInspectable *> *>), Entries.PutVoid());
            if (FAILED(Status))
                return Status;

            if (m_Marshaling)
            {
                rt::ComPtr<wfc::IMap<HSTRING, IInspectable *>> Map;
                UINT32 Count = 0;
                Status = Set->QueryInterface(__uuidof(wfc::IMap<HSTRING, IInspectable *>), Map.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Map->get_Size(&Count);
                if (SUCCEEDED(Status))
                    Status = m_Writer->WriteUInt32(Count);
                if (FAILED(Status))
                    return Status;
            }

            rt::ComPtr<wfc::IIterator<wfc::IKeyValuePair<HSTRING, IInspectable *> *>> Cursor;
            boolean More = FALSE;
            Status = Entries->First(Cursor.Put());
            if (SUCCEEDED(Status))
                Status = Cursor->get_HasCurrent(&More);
            while (SUCCEEDED(Status) && More)
            {
                rt::ComPtr<wfc::IKeyValuePair<HSTRING, IInspectable *>> Entry;
                rt::String Key;
                rt::ComPtr<IInspectable> Value, KeyValue;
                Status = Cursor->get_Current(Entry.Put());
                if (SUCCEEDED(Status))
                    Status = Entry->get_Key(Key.Put());
                if (SUCCEEDED(Status))
                    Status = Entry->get_Value(Value.Put());
                if (SUCCEEDED(Status))
                    Status = m_Statics->CreateString(Key.Get(), KeyValue.Put());
                if (SUCCEEDED(Status))
                    Status = WriteValue(KeyValue.Get());
                if (SUCCEEDED(Status))
                    Status = WriteValue(Value.Get());
                if (SUCCEEDED(Status))
                    Status = Cursor->MoveNext(&More);
            }
            return Status;
        }

        HRESULT
        WriteValue(
            IInspectable *Value)
        {
            if (!Value)
                return m_Writer->WriteUInt32(PT::PropertyType_Empty);

            rt::ComPtr<wf::IPropertyValue> Property;
            PT Kind;
            HRESULT Status = KindOf(Value, Property, &Kind);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteUInt32(Kind);
            if (FAILED(Status))
                return Status;

            wf::IPropertyValue *P = Property.Get();
            switch (Kind)
            {
                case PT::PropertyType_Empty: return S_OK;
                case PT::PropertyType_UInt8: return Scalar<BYTE>(P, &wf::IPropertyValue::GetUInt8, &wss::IDataWriter::WriteByte);
                case PT::PropertyType_Int16: return Scalar<INT16>(P, &wf::IPropertyValue::GetInt16, &wss::IDataWriter::WriteInt16);
                case PT::PropertyType_UInt16: return Scalar<UINT16>(P, &wf::IPropertyValue::GetUInt16, &wss::IDataWriter::WriteUInt16);
                case PT::PropertyType_Int32: return Scalar<INT32>(P, &wf::IPropertyValue::GetInt32, &wss::IDataWriter::WriteInt32);
                case PT::PropertyType_UInt32: return Scalar<UINT32>(P, &wf::IPropertyValue::GetUInt32, &wss::IDataWriter::WriteUInt32);
                case PT::PropertyType_Int64: return Scalar<INT64>(P, &wf::IPropertyValue::GetInt64, &wss::IDataWriter::WriteInt64);
                case PT::PropertyType_UInt64: return Scalar<UINT64>(P, &wf::IPropertyValue::GetUInt64, &wss::IDataWriter::WriteUInt64);
                case PT::PropertyType_Single: return Scalar<FLOAT>(P, &wf::IPropertyValue::GetSingle, &wss::IDataWriter::WriteSingle);
                case PT::PropertyType_Double: return Scalar<DOUBLE>(P, &wf::IPropertyValue::GetDouble, &wss::IDataWriter::WriteDouble);
                case PT::PropertyType_Char16: return Scalar<WCHAR>(P, &wf::IPropertyValue::GetChar16, &wss::IDataWriter::WriteUInt16);
                case PT::PropertyType_Boolean: return Scalar<boolean>(P, &wf::IPropertyValue::GetBoolean, &wss::IDataWriter::WriteBoolean);
                case PT::PropertyType_Guid: return Scalar<GUID>(P, &wf::IPropertyValue::GetGuid, &wss::IDataWriter::WriteGuid);
                case PT::PropertyType_DateTime: return Scalar<wf::DateTime>(P, &wf::IPropertyValue::GetDateTime, &wss::IDataWriter::WriteDateTime);
                case PT::PropertyType_TimeSpan: return Scalar<wf::TimeSpan>(P, &wf::IPropertyValue::GetTimeSpan, &wss::IDataWriter::WriteTimeSpan);
                case PT::PropertyType_String:
                {
                    rt::String Text;
                    Status = P->GetString(Text.Put());
                    return SUCCEEDED(Status) ? PutString(Text.Get()) : Status;
                }
                case PT::PropertyType_Point:
                {
                    wf::Point Value = {};
                    Status = P->GetPoint(&Value);
                    return SUCCEEDED(Status) ? PutFloats({ Value.X, Value.Y }) : Status;
                }
                case PT::PropertyType_Size:
                {
                    wf::Size Value = {};
                    Status = P->GetSize(&Value);
                    return SUCCEEDED(Status) ? PutFloats({ Value.Width, Value.Height }) : Status;
                }
                case PT::PropertyType_Rect:
                {
                    wf::Rect Value = {};
                    Status = P->GetRect(&Value);
                    return SUCCEEDED(Status) ? PutFloats({ Value.X, Value.Y, Value.Width, Value.Height }) : Status;
                }
                case PT::PropertyType_Inspectable: return WriteObject(Value);
                case PT::PropertyType_UInt8Array:
                {
                    OwnedArray<BYTE> Items;
                    Status = P->GetUInt8Array(&Items.Count, &Items.Items);
                    if (SUCCEEDED(Status))
                        Status = m_Writer->WriteUInt32(Items.Count);
                    if (SUCCEEDED(Status))
                        Status = m_Writer->WriteBytes(Items.Count, Items.Items);
                    return Status;
                }
                case PT::PropertyType_Int16Array: return Array<INT16>(P, &wf::IPropertyValue::GetInt16Array, &wss::IDataWriter::WriteInt16);
                case PT::PropertyType_UInt16Array: return Array<UINT16>(P, &wf::IPropertyValue::GetUInt16Array, &wss::IDataWriter::WriteUInt16);
                case PT::PropertyType_Int32Array: return Array<INT32>(P, &wf::IPropertyValue::GetInt32Array, &wss::IDataWriter::WriteInt32);
                case PT::PropertyType_UInt32Array: return Array<UINT32>(P, &wf::IPropertyValue::GetUInt32Array, &wss::IDataWriter::WriteUInt32);
                case PT::PropertyType_Int64Array: return Array<INT64>(P, &wf::IPropertyValue::GetInt64Array, &wss::IDataWriter::WriteInt64);
                case PT::PropertyType_UInt64Array: return Array<UINT64>(P, &wf::IPropertyValue::GetUInt64Array, &wss::IDataWriter::WriteUInt64);
                case PT::PropertyType_SingleArray: return Array<FLOAT>(P, &wf::IPropertyValue::GetSingleArray, &wss::IDataWriter::WriteSingle);
                case PT::PropertyType_DoubleArray: return Array<DOUBLE>(P, &wf::IPropertyValue::GetDoubleArray, &wss::IDataWriter::WriteDouble);
                case PT::PropertyType_Char16Array: return Array<WCHAR>(P, &wf::IPropertyValue::GetChar16Array, &wss::IDataWriter::WriteUInt16);
                case PT::PropertyType_BooleanArray: return Array<boolean>(P, &wf::IPropertyValue::GetBooleanArray, &wss::IDataWriter::WriteBoolean);
                case PT::PropertyType_GuidArray: return Array<GUID>(P, &wf::IPropertyValue::GetGuidArray, &wss::IDataWriter::WriteGuid);
                case PT::PropertyType_DateTimeArray: return Array<wf::DateTime>(P, &wf::IPropertyValue::GetDateTimeArray, &wss::IDataWriter::WriteDateTime);
                case PT::PropertyType_TimeSpanArray: return Array<wf::TimeSpan>(P, &wf::IPropertyValue::GetTimeSpanArray, &wss::IDataWriter::WriteTimeSpan);
                case PT::PropertyType_StringArray:
                {
                    OwnedArray<HSTRING> Items;
                    Status = P->GetStringArray(&Items.Count, &Items.Items);
                    if (SUCCEEDED(Status))
                        Status = m_Writer->WriteUInt32(Items.Count);
                    for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Items.Count; Index++)
                        Status = PutString(Items.Items[Index]);
                    return Status;
                }
                case PT::PropertyType_InspectableArray:
                {
                    OwnedArray<IInspectable *> Items;
                    Status = P->GetInspectableArray(&Items.Count, &Items.Items);
                    if (SUCCEEDED(Status))
                        Status = m_Writer->WriteUInt32(Items.Count);
                    for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Items.Count; Index++)
                        Status = WriteValue(Items.Items[Index]);
                    return Status;
                }
                case PT::PropertyType_PointArray: return Pairs<wf::Point>(P, &wf::IPropertyValue::GetPointArray);
                case PT::PropertyType_SizeArray: return Pairs<wf::Size>(P, &wf::IPropertyValue::GetSizeArray);
                case PT::PropertyType_RectArray: return Pairs<wf::Rect>(P, &wf::IPropertyValue::GetRectArray);
                default: return E_INVALIDARG;
            }
        }

    private:
        template <class T, class Get, class Put>
        HRESULT
        Scalar(
            wf::IPropertyValue *Property,
            Get Getter,
            Put Putter)
        {
            T Value = {};
            const HRESULT Status = (Property->*Getter)(&Value);
            if (FAILED(Status))
                return Status;
            return (m_Writer->*Putter)(Value);
        }

        template <class T, class Get, class Put>
        HRESULT
        Array(
            wf::IPropertyValue *Property,
            Get Getter,
            Put Putter)
        {
            OwnedArray<T> Items;
            HRESULT Status = (Property->*Getter)(&Items.Count, &Items.Items);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteUInt32(Items.Count);
            for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Items.Count; Index++)
                Status = (m_Writer->*Putter)(Items.Items[Index]);
            return Status;
        }

        /* Point, Size and Rect elements are runs of floats */
        template <class T, class Get>
        HRESULT
        Pairs(
            wf::IPropertyValue *Property,
            Get Getter)
        {
            OwnedArray<T> Items;
            HRESULT Status = (Property->*Getter)(&Items.Count, &Items.Items);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteUInt32(Items.Count);
            for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Items.Count; Index++)
            {
                const FLOAT *Floats = reinterpret_cast<const FLOAT *>(&Items.Items[Index]);
                for (size_t Part = 0; SUCCEEDED(Status) && Part < sizeof(T) / sizeof(FLOAT); Part++)
                    Status = m_Writer->WriteSingle(Floats[Part]);
            }
            return Status;
        }

        HRESULT
        PutFloats(
            std::initializer_list<FLOAT> Values)
        {
            HRESULT Status = S_OK;
            for (const FLOAT Value : Values)
            {
                if (SUCCEEDED(Status))
                    Status = m_Writer->WriteSingle(Value);
            }
            return Status;
        }

        HRESULT
        PutString(
            HSTRING Text)
        {
            UINT32 Length = 0;
            HRESULT Status = m_Writer->MeasureString(Text, &Length);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteUInt32(Length);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteString(Text, &Length);
            return Status;
        }

        /* Only property sets can be carried, unless the stream itself takes objects */
        HRESULT
        WriteObject(
            IInspectable *Value)
        {
            if (m_Marshaling)
            {
                rt::ComPtr<IObjectStreamCodec> Codec;
                HRESULT Status = m_Writer->QueryInterface(__uuidof(IObjectStreamCodec), Codec.PutVoid());
                if (SUCCEEDED(Status))
                    Status = m_Writer->WriteGuid(__uuidof(IInspectable));
                if (SUCCEEDED(Status))
                    Status = Codec->WriteObject(Value);
                return Status;
            }

            rt::ComPtr<wfc::IPropertySet> Nested;
            rt::ComPtr<wss::IBuffer> Blob;
            UINT32 Length = 0;
            HRESULT Status = Value->QueryInterface(__uuidof(wfc::IPropertySet), Nested.PutVoid());
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteGuid(__uuidof(wfc::IPropertySet));
            if (SUCCEEDED(Status))
                Status = WtSerializePropertySet(Nested.Get(), Blob.Put());
            if (SUCCEEDED(Status))
                Status = Blob->get_Length(&Length);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteUInt32(Length);
            if (SUCCEEDED(Status))
                Status = m_Writer->WriteBuffer(Blob.Get());
            return Status;
        }

        wss::IDataWriter *m_Writer;
        wf::IPropertyValueStatics *m_Statics;
        bool m_Marshaling;
    };

    class SetReader
    {
    public:
        SetReader(
            wss::IDataReader *Reader,
            wf::IPropertyValueStatics *Statics,
            bool Marshaling) noexcept : m_Reader(Reader), m_Statics(Statics), m_Marshaling(Marshaling)
        {
            rt::ComPtr<IObjectStreamCodec> Codec;
            if (SUCCEEDED(Reader->QueryInterface(__uuidof(IObjectStreamCodec), Codec.PutVoid())))
                m_Trusted = true;
        }

        /* Adds the entries to the set; entries read before a failure stay */
        HRESULT
        ReadEntries(
            IInspectable *Set)
        {
            rt::ComPtr<wfc::IMap<HSTRING, IInspectable *>> Map;
            HRESULT Status = Set->QueryInterface(__uuidof(wfc::IMap<HSTRING, IInspectable *>), Map.PutVoid());
            if (FAILED(Status))
                return Status;

            UINT32 Count = 0;
            if (m_Marshaling)
            {
                Status = m_Reader->ReadUInt32(&Count);
                if (FAILED(Status))
                    return Status;
            }

            for (UINT32 Index = 0;; Index++)
            {
                if (m_Marshaling && Index == Count)
                    break;
                if (!m_Marshaling && !Unread())
                    break;

                rt::ComPtr<IInspectable> KeyValue, Value;
                rt::ComPtr<wf::IPropertyValue> KeyProperty;
                rt::String Key;
                boolean Replaced;
                Status = ReadValue(KeyValue.Put());
                if (FAILED(Status))
                    return Status;
                if (!KeyValue || FAILED(KeyValue.As(KeyProperty)))
                    return TYPE_E_TYPEMISMATCH;
                Status = KeyProperty->GetString(Key.Put());
                if (SUCCEEDED(Status))
                    Status = ReadValue(Value.Put());
                if (SUCCEEDED(Status))
                    Status = Map->Insert(Key.Get(), Value.Get(), &Replaced);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        HRESULT
        ReadValue(
            IInspectable **Value)
        {
            *Value = nullptr;
            UINT32 Kind = 0;
            HRESULT Status = m_Reader->ReadUInt32(&Kind);
            if (FAILED(Status))
                return Status;

            wss::IDataReader *R = m_Reader;
            wf::IPropertyValueStatics *S = m_Statics;
            switch (static_cast<PT>(Kind))
            {
                case PT::PropertyType_Empty: return S_OK;
                case PT::PropertyType_UInt8: return Scalar<BYTE>(&wss::IDataReader::ReadByte, &wf::IPropertyValueStatics::CreateUInt8, Value);
                case PT::PropertyType_Int16: return Scalar<INT16>(&wss::IDataReader::ReadInt16, &wf::IPropertyValueStatics::CreateInt16, Value);
                case PT::PropertyType_UInt16: return Scalar<UINT16>(&wss::IDataReader::ReadUInt16, &wf::IPropertyValueStatics::CreateUInt16, Value);
                case PT::PropertyType_Int32: return Scalar<INT32>(&wss::IDataReader::ReadInt32, &wf::IPropertyValueStatics::CreateInt32, Value);
                case PT::PropertyType_UInt32: return Scalar<UINT32>(&wss::IDataReader::ReadUInt32, &wf::IPropertyValueStatics::CreateUInt32, Value);
                case PT::PropertyType_Int64: return Scalar<INT64>(&wss::IDataReader::ReadInt64, &wf::IPropertyValueStatics::CreateInt64, Value);
                case PT::PropertyType_UInt64: return Scalar<UINT64>(&wss::IDataReader::ReadUInt64, &wf::IPropertyValueStatics::CreateUInt64, Value);
                case PT::PropertyType_Single: return Scalar<FLOAT>(&wss::IDataReader::ReadSingle, &wf::IPropertyValueStatics::CreateSingle, Value);
                case PT::PropertyType_Double: return Scalar<DOUBLE>(&wss::IDataReader::ReadDouble, &wf::IPropertyValueStatics::CreateDouble, Value);
                case PT::PropertyType_Char16: return Scalar<UINT16>(&wss::IDataReader::ReadUInt16, &wf::IPropertyValueStatics::CreateChar16, Value);
                case PT::PropertyType_Boolean: return Scalar<boolean>(&wss::IDataReader::ReadBoolean, &wf::IPropertyValueStatics::CreateBoolean, Value);
                case PT::PropertyType_Guid: return Scalar<GUID>(&wss::IDataReader::ReadGuid, &wf::IPropertyValueStatics::CreateGuid, Value);
                case PT::PropertyType_DateTime: return Scalar<wf::DateTime>(&wss::IDataReader::ReadDateTime, &wf::IPropertyValueStatics::CreateDateTime, Value);
                case PT::PropertyType_TimeSpan: return Scalar<wf::TimeSpan>(&wss::IDataReader::ReadTimeSpan, &wf::IPropertyValueStatics::CreateTimeSpan, Value);
                case PT::PropertyType_String:
                {
                    rt::String Text;
                    Status = TakeString(Text);
                    return SUCCEEDED(Status) ? S->CreateString(Text.Get(), Value) : Status;
                }
                case PT::PropertyType_Point:
                {
                    wf::Point Item = {};
                    Status = TakeFloats(&Item.X, 2);
                    return SUCCEEDED(Status) ? S->CreatePoint(Item, Value) : Status;
                }
                case PT::PropertyType_Size:
                {
                    wf::Size Item = {};
                    Status = TakeFloats(&Item.Width, 2);
                    return SUCCEEDED(Status) ? S->CreateSize(Item, Value) : Status;
                }
                case PT::PropertyType_Rect:
                {
                    wf::Rect Item = {};
                    Status = TakeFloats(&Item.X, 4);
                    return SUCCEEDED(Status) ? S->CreateRect(Item, Value) : Status;
                }
                case PT::PropertyType_Inspectable: return ReadObject(Value);
                case PT::PropertyType_UInt8Array:
                {
                    std::vector<BYTE> Items;
                    Status = TakeCount(Items, 1);
                    if (SUCCEEDED(Status))
                        Status = R->ReadBytes(static_cast<UINT32>(Items.size()), Items.data());
                    return SUCCEEDED(Status) ? S->CreateUInt8Array(static_cast<UINT32>(Items.size()), Items.data(), Value) : Status;
                }
                case PT::PropertyType_Int16Array: return Array<INT16>(&wss::IDataReader::ReadInt16, &wf::IPropertyValueStatics::CreateInt16Array, Value);
                case PT::PropertyType_UInt16Array: return Array<UINT16>(&wss::IDataReader::ReadUInt16, &wf::IPropertyValueStatics::CreateUInt16Array, Value);
                case PT::PropertyType_Int32Array: return Array<INT32>(&wss::IDataReader::ReadInt32, &wf::IPropertyValueStatics::CreateInt32Array, Value);
                case PT::PropertyType_UInt32Array: return Array<UINT32>(&wss::IDataReader::ReadUInt32, &wf::IPropertyValueStatics::CreateUInt32Array, Value);
                case PT::PropertyType_Int64Array: return Array<INT64>(&wss::IDataReader::ReadInt64, &wf::IPropertyValueStatics::CreateInt64Array, Value);
                case PT::PropertyType_UInt64Array: return Array<UINT64>(&wss::IDataReader::ReadUInt64, &wf::IPropertyValueStatics::CreateUInt64Array, Value);
                case PT::PropertyType_SingleArray: return Array<FLOAT>(&wss::IDataReader::ReadSingle, &wf::IPropertyValueStatics::CreateSingleArray, Value);
                case PT::PropertyType_DoubleArray: return Array<DOUBLE>(&wss::IDataReader::ReadDouble, &wf::IPropertyValueStatics::CreateDoubleArray, Value);
                case PT::PropertyType_Char16Array: return Array<WCHAR, UINT16>(&wss::IDataReader::ReadUInt16, &wf::IPropertyValueStatics::CreateChar16Array, Value);
                case PT::PropertyType_BooleanArray: return Array<boolean>(&wss::IDataReader::ReadBoolean, &wf::IPropertyValueStatics::CreateBooleanArray, Value);
                case PT::PropertyType_GuidArray: return Array<GUID>(&wss::IDataReader::ReadGuid, &wf::IPropertyValueStatics::CreateGuidArray, Value);
                case PT::PropertyType_DateTimeArray: return Array<wf::DateTime>(&wss::IDataReader::ReadDateTime, &wf::IPropertyValueStatics::CreateDateTimeArray, Value);
                case PT::PropertyType_TimeSpanArray: return Array<wf::TimeSpan>(&wss::IDataReader::ReadTimeSpan, &wf::IPropertyValueStatics::CreateTimeSpanArray, Value);
                case PT::PropertyType_PointArray: return FloatArray<wf::Point>(&wf::IPropertyValueStatics::CreatePointArray, Value);
                case PT::PropertyType_SizeArray: return FloatArray<wf::Size>(&wf::IPropertyValueStatics::CreateSizeArray, Value);
                case PT::PropertyType_RectArray: return FloatArray<wf::Rect>(&wf::IPropertyValueStatics::CreateRectArray, Value);
                case PT::PropertyType_StringArray:
                {
                    std::vector<rt::String> Items;
                    Status = TakeCount(Items, sizeof(UINT32));
                    for (size_t Index = 0; SUCCEEDED(Status) && Index < Items.size(); Index++)
                        Status = TakeString(Items[Index]);
                    if (FAILED(Status))
                        return Status;
                    std::vector<HSTRING> Raw(Items.size());
                    for (size_t Index = 0; Index < Items.size(); Index++)
                        Raw[Index] = Items[Index].Get();
                    return S->CreateStringArray(static_cast<UINT32>(Raw.size()), Raw.data(), Value);
                }
                case PT::PropertyType_InspectableArray:
                {
                    UINT32 Count = 0;
                    Status = R->ReadUInt32(&Count);
                    if (FAILED(Status))
                        return Status;
                    std::vector<rt::ComPtr<IInspectable>> Items;
                    std::vector<IInspectable *> Raw;
                    try
                    {
                        Items.resize(Count);
                        Raw.resize(Count);
                    }
                    catch (...)
                    {
                        return E_OUTOFMEMORY;
                    }
                    for (UINT32 Index = 0; Index < Count; Index++)
                    {
                        Status = ReadValue(Items[Index].Put());
                        if (FAILED(Status))
                            return Status;
                        Raw[Index] = Items[Index].Get();
                    }
                    return S->CreateInspectableArray(Count, Raw.data(), Value);
                }
                default: return E_INVALIDARG;
            }
        }

    private:
        UINT32
        Unread()
        {
            UINT32 Left = 0;
            m_Reader->get_UnconsumedBufferLength(&Left);
            return Left;
        }

        /* A declared size larger than what is left is malformed input, unless the stream vouches for it */
        HRESULT
        CheckRoom(
            UINT64 Bytes)
        {
            if (!m_Trusted && Bytes > Unread())
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            return S_OK;
        }

        template <class T, class Read, class Create>
        HRESULT
        Scalar(
            Read Reader,
            Create Creator,
            IInspectable **Value)
        {
            T Item = {};
            const HRESULT Status = (m_Reader->*Reader)(&Item);
            if (FAILED(Status))
                return Status;
            return (m_Statics->*Creator)(Item, Value);
        }

        template <class T>
        HRESULT
        TakeCount(
            std::vector<T> &Items,
            UINT32 ElementSize)
        {
            UINT32 Count = 0;
            HRESULT Status = m_Reader->ReadUInt32(&Count);
            if (SUCCEEDED(Status))
                Status = CheckRoom(static_cast<UINT64>(Count) * ElementSize);
            if (FAILED(Status))
                return Status;
            try
            {
                Items.resize(Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* Raw is what the reader produces, for Char16 elements read as UInt16 */
        template <class T, class Raw = T, class Read, class Create>
        HRESULT
        Array(
            Read Reader,
            Create Creator,
            IInspectable **Value)
        {
            std::vector<T> Items;
            HRESULT Status = TakeCount(Items, sizeof(T));
            for (size_t Index = 0; SUCCEEDED(Status) && Index < Items.size(); Index++)
            {
                Raw Item = {};
                Status = (m_Reader->*Reader)(&Item);
                Items[Index] = static_cast<T>(Item);
            }
            if (FAILED(Status))
                return Status;
            return (m_Statics->*Creator)(static_cast<UINT32>(Items.size()), Items.data(), Value);
        }

        template <class T, class Create>
        HRESULT
        FloatArray(
            Create Creator,
            IInspectable **Value)
        {
            std::vector<T> Items;
            HRESULT Status = TakeCount(Items, sizeof(T) > 8 ? 16 : 8);
            for (size_t Index = 0; SUCCEEDED(Status) && Index < Items.size(); Index++)
                Status = TakeFloats(reinterpret_cast<FLOAT *>(&Items[Index]), sizeof(T) / sizeof(FLOAT));
            if (FAILED(Status))
                return Status;
            return (m_Statics->*Creator)(static_cast<UINT32>(Items.size()), Items.data(), Value);
        }

        HRESULT
        TakeFloats(
            FLOAT *Floats,
            size_t Count)
        {
            HRESULT Status = S_OK;
            for (size_t Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                Status = m_Reader->ReadSingle(&Floats[Index]);
            return Status;
        }

        HRESULT
        TakeString(
            rt::String &Text)
        {
            UINT32 Length = 0;
            HRESULT Status = m_Reader->ReadUInt32(&Length);
            if (SUCCEEDED(Status))
                Status = CheckRoom(Length);
            if (SUCCEEDED(Status))
                Status = m_Reader->ReadString(Length, Text.Put());
            return Status;
        }

        HRESULT
        ReadObject(
            IInspectable **Value)
        {
            GUID Kind = {};
            HRESULT Status = m_Reader->ReadGuid(&Kind);
            if (FAILED(Status))
                return Status;

            if (IsEqualGUID(Kind, __uuidof(wfc::IPropertySet)))
            {
                rt::ComPtr<wfc::IPropertySet> Nested;
                rt::ComPtr<wss::IBuffer> Blob;
                UINT32 Length = 0;
                Status = WtCreateValueSet(Nested.Put());
                if (SUCCEEDED(Status))
                    Status = m_Reader->ReadUInt32(&Length);
                if (SUCCEEDED(Status))
                    Status = m_Reader->ReadBuffer(Length, Blob.Put());
                if (SUCCEEDED(Status))
                    Status = WtDeserializePropertySet(Nested.Get(), Blob.Get());
                if (SUCCEEDED(Status))
                    Status = Nested->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Value));
                return Status;
            }
            if (IsEqualGUID(Kind, __uuidof(IInspectable)))
            {
                rt::ComPtr<IObjectStreamCodec> Codec;
                Status = m_Reader->QueryInterface(__uuidof(IObjectStreamCodec), Codec.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Codec->ReadObject(Value);
                return Status;
            }
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        wss::IDataReader *m_Reader;
        wf::IPropertyValueStatics *m_Statics;
        bool m_Marshaling;
        bool m_Trusted = false;
    };

    HRESULT
    WriteSetTo(
        IInspectable *Set,
        wss::IDataWriter *Writer,
        bool Marshaling)
    {
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = ValueStatics(Statics);
        if (FAILED(Status))
            return Status;
        return SetWriter(Writer, Statics.Get(), Marshaling).WriteEntries(Set);
    }

    HRESULT
    ReadSetFrom(
        IInspectable *Set,
        wss::IDataReader *Reader,
        bool Marshaling)
    {
        rt::ComPtr<wf::IPropertyValueStatics> Statics;
        const HRESULT Status = ValueStatics(Statics);
        if (FAILED(Status))
            return Status;
        return SetReader(Reader, Statics.Get(), Marshaling).ReadEntries(Set);
    }

    class PropertySetSerializer final
        : public rt::Object<PropertySetSerializer, wss::IPropertySetSerializer, IPropertySetStreamCodec>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.Detail.IPropertySetSerializer"; }

        STDMETHODIMP
        Serialize(
            wfc::IPropertySet *Set,
            wss::IBuffer **Result) override
        {
            if (!Set || !Result)
                return E_POINTER;
            return WtSerializePropertySet(Set, Result);
        }

        STDMETHODIMP
        Deserialize(
            wfc::IPropertySet *Set,
            wss::IBuffer *Buffer) override
        {
            if (!Buffer)
                return E_INVALIDARG;
            if (!Set)
                return E_POINTER;
            return WtDeserializePropertySet(Set, Buffer);
        }

        STDMETHODIMP
        WriteSet(
            wfc::IPropertySet *Set,
            wss::IDataWriter *Writer) override
        {
            if (!Set || !Writer)
                return E_POINTER;
            return WriteSetTo(Set, Writer, true);
        }

        STDMETHODIMP
        ReadSet(
            wfc::IPropertySet *Set,
            wss::IDataReader *Reader) override
        {
            if (!Set || !Reader)
                return E_POINTER;
            return ReadSetFrom(Set, Reader, true);
        }
    };
}

HRESULT
WtSerializePropertySet(
    _In_ wfc::IPropertySet *Set,
    _Outptr_ wss::IBuffer **Result) noexcept
{
    *Result = nullptr;
    rt::ComPtr<wss::IDataWriter> Writer;
    HRESULT Status = WtCreateDataWriter(Writer.Put());
    if (SUCCEEDED(Status))
        Status = Writer->WriteUInt32(FormatVersion);
    if (SUCCEEDED(Status))
        Status = WriteSetTo(Set, Writer.Get(), false);
    if (SUCCEEDED(Status))
        Status = Writer->DetachBuffer(Result);
    return Status;
}

HRESULT
WtDeserializePropertySet(
    _In_ wfc::IPropertySet *Set,
    _In_ wss::IBuffer *Buffer) noexcept
{
    rt::ComPtr<wss::IDataReader> Reader;
    UINT32 Left = 0, Version = 0;
    HRESULT Status = WtCreateDataReader(Buffer, Reader.Put());
    if (SUCCEEDED(Status))
        Status = Reader->get_UnconsumedBufferLength(&Left);
    if (SUCCEEDED(Status) && !Left)
        Status = E_BOUNDS;
    if (SUCCEEDED(Status))
        Status = Reader->ReadUInt32(&Version);
    if (SUCCEEDED(Status) && Version > FormatVersion)
        Status = E_INVALIDARG;
    if (SUCCEEDED(Status))
        Status = ReadSetFrom(Set, Reader.Get(), false);
    return Status;
}

/* What a ValueSet takes: property values the serializer can write, property sets, and arrays of those */
bool
WtIsSerializable(
    _In_opt_ IInspectable *Value) noexcept
{
    if (!Value)
        return true;

    rt::ComPtr<wf::IPropertyValue> Property;
    PT Kind;
    if (FAILED(KindOf(Value, Property, &Kind)))
        return false;

    if ((Kind >= PT::PropertyType_UInt8 && Kind <= PT::PropertyType_String) || (Kind >= PT::PropertyType_DateTime && Kind <= PT::PropertyType_Rect))
        return true;
    if ((Kind >= PT::PropertyType_UInt8Array && Kind <= PT::PropertyType_StringArray) ||
        (Kind >= PT::PropertyType_DateTimeArray && Kind <= PT::PropertyType_RectArray))
        return true;
    if (Kind == PT::PropertyType_Inspectable)
    {
        rt::ComPtr<wfc::IPropertySet> Set;
        return SUCCEEDED(Value->QueryInterface(__uuidof(wfc::IPropertySet), Set.PutVoid()));
    }
    if (Kind == PT::PropertyType_InspectableArray)
    {
        OwnedArray<IInspectable *> Items;
        if (FAILED(Property->GetInspectableArray(&Items.Count, &Items.Items)))
            return false;
        for (UINT32 Index = 0; Index < Items.Count; Index++)
        {
            if (!WtIsSerializable(Items.Items[Index]))
                return false;
        }
        return true;
    }
    return false;
}

extern "C"
HRESULT
WINAPI
RoCreatePropertySetSerializer(
    _Outptr_ wss::IPropertySetSerializer **Serializer)
{
    if (!Serializer)
        return E_POINTER;
    return rt::MakeAs<wss::IPropertySetSerializer>(new (std::nothrow) PropertySetSerializer(), Serializer);
}
