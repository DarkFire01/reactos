/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation.PropertyValue: boxed scalars and arrays
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

#include <limits>
#include <utility>
#include <vector>

namespace
{
    namespace wf = ABI::Windows::Foundation;
    using PT = wf::PropertyType;

    /* What each property type is: its ABI type, its name, whether it is a number, and its IReference */
    template <PT Kind>
    struct KindInfo;

#define RTWT_KIND(Kind, AbiType, Logical, ShortName, IsNumber)                                                              \
    template <>                                                                                                             \
    struct KindInfo<PT::PropertyType_##Kind>                                                                                \
    {                                                                                                                       \
        using Type = AbiType;                                                                                               \
        using Reference = wf::IReference<Logical>;                                                                          \
        using ReferenceArray = wf::IReferenceArray<Logical>;                                                                \
        static constexpr bool Numeric = IsNumber;                                                                           \
        static constexpr const wchar_t *ScalarName = L"Windows.Foundation.IReference`1<" ShortName L">";                    \
        static constexpr const wchar_t *ArrayName = L"Windows.Foundation.IReferenceArray`1<" ShortName L">";                \
    };

    RTWT_KIND(UInt8, BYTE, BYTE, L"UInt8", true)
    RTWT_KIND(Int16, INT16, INT16, L"Int16", true)
    RTWT_KIND(UInt16, UINT16, UINT16, L"UInt16", true)
    RTWT_KIND(Int32, INT32, INT32, L"Int32", true)
    RTWT_KIND(UInt32, UINT32, UINT32, L"UInt32", true)
    RTWT_KIND(Int64, INT64, INT64, L"Int64", true)
    RTWT_KIND(UInt64, UINT64, UINT64, L"UInt64", true)
    RTWT_KIND(Single, FLOAT, FLOAT, L"Single", true)
    RTWT_KIND(Double, DOUBLE, DOUBLE, L"Double", true)
    RTWT_KIND(Char16, WCHAR, WCHAR, L"Char16", false)
    RTWT_KIND(Boolean, boolean, bool, L"Boolean", false)
    RTWT_KIND(String, HSTRING, HSTRING, L"String", false)
    RTWT_KIND(Guid, GUID, GUID, L"Guid", false)
    RTWT_KIND(DateTime, wf::DateTime, wf::DateTime, L"Windows.Foundation.DateTime", false)
    RTWT_KIND(TimeSpan, wf::TimeSpan, wf::TimeSpan, L"Windows.Foundation.TimeSpan", false)
    RTWT_KIND(Point, wf::Point, wf::Point, L"Windows.Foundation.Point", false)
    RTWT_KIND(Size, wf::Size, wf::Size, L"Windows.Foundation.Size", false)
    RTWT_KIND(Rect, wf::Rect, wf::Rect, L"Windows.Foundation.Rect", false)
    RTWT_KIND(Inspectable, IInspectable *, IInspectable *, L"Object", false)

#undef RTWT_KIND

    template <PT Kind>
    using AbiOf = typename KindInfo<Kind>::Type;

    template <PT Kind>
    using StorageOf = typename rt::Abi<AbiOf<Kind>>::Storage;

    /* 2 to the power of the type's value bits: the first value past its range, exact in a double */
    template <class T>
    constexpr double
    RangeEnd() noexcept
    {
        double Value = 1;
        for (int Bit = 0; Bit < std::numeric_limits<T>::digits; ++Bit)
            Value *= 2;
        return Value;
    }

    template <class T>
    constexpr double
    RangeStart() noexcept
    {
        return std::numeric_limits<T>::is_signed ? -RangeEnd<T>() : 0.0;
    }

    /*
     * A number converts only when the target holds the very same value: no rounding, no truncation, no
     * sign change. Anything else is DISP_E_OVERFLOW, which is what Windows reports.
     */
    template <class Target, class Source>
    HRESULT
    ConvertNumber(
        Source Value,
        Target *Out) noexcept
    {
        if constexpr (std::is_floating_point_v<Source> && std::is_floating_point_v<Target>)
        {
            const Target Converted = static_cast<Target>(Value);
            if (Value == Value && static_cast<Source>(Converted) != Value)
                return DISP_E_OVERFLOW;
            *Out = Converted;
        }
        else if constexpr (std::is_floating_point_v<Source>)
        {
            if (!(Value >= RangeStart<Target>() && Value < RangeEnd<Target>()))
                return DISP_E_OVERFLOW;
            const Target Converted = static_cast<Target>(Value);
            if (static_cast<Source>(Converted) != Value)
                return DISP_E_OVERFLOW;
            *Out = Converted;
        }
        else if constexpr (std::is_floating_point_v<Target>)
        {
            const Target Converted = static_cast<Target>(Value);
            if (!(Converted >= RangeStart<Source>() && Converted < RangeEnd<Source>()) || static_cast<Source>(Converted) != Value)
                return DISP_E_OVERFLOW;
            *Out = Converted;
        }
        else
        {
            if (!std::in_range<Target>(Value))
                return DISP_E_OVERFLOW;
            *Out = static_cast<Target>(Value);
        }
        return S_OK;
    }

    int
    HexDigit(
        WCHAR Char) noexcept
    {
        if (Char >= L'0' && Char <= L'9')
            return Char - L'0';
        if (Char >= L'a' && Char <= L'f')
            return Char - L'a' + 10;
        if (Char >= L'A' && Char <= L'F')
            return Char - L'A' + 10;
        return -1;
    }

    /* {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}, the only form a string converts from */
    HRESULT
    ParseGuid(
        HSTRING Text,
        GUID *Out) noexcept
    {
        const std::wstring_view Source = rt::View(Text);
        static constexpr int Groups[] = { 8, 4, 4, 4, 12 };
        unsigned char Bytes[16];
        size_t Where = 1;
        int Byte = 0;

        if (Source.size() != 38 || Source.front() != L'{' || Source.back() != L'}')
            return TYPE_E_TYPEMISMATCH;

        for (int Group = 0; Group < 5; Group++)
        {
            for (int Pair = 0; Pair < Groups[Group] / 2; Pair++)
            {
                const int High = HexDigit(Source[Where]), Low = HexDigit(Source[Where + 1]);
                if (High < 0 || Low < 0)
                    return TYPE_E_TYPEMISMATCH;
                Bytes[Byte++] = static_cast<unsigned char>(High * 16 + Low);
                Where += 2;
            }
            if (Group < 4 && Source[Where++] != L'-')
                return TYPE_E_TYPEMISMATCH;
        }

        Out->Data1 = (ULONG(Bytes[0]) << 24) | (ULONG(Bytes[1]) << 16) | (ULONG(Bytes[2]) << 8) | Bytes[3];
        Out->Data2 = static_cast<USHORT>((Bytes[4] << 8) | Bytes[5]);
        Out->Data3 = static_cast<USHORT>((Bytes[6] << 8) | Bytes[7]);
        for (int Index = 0; Index < 8; Index++)
            Out->Data4[Index] = Bytes[8 + Index];
        return S_OK;
    }

    /* Lowercase and without braces, as Windows formats a Guid value as text */
    HRESULT
    FormatGuid(
        const GUID &Value,
        HSTRING *Out) noexcept
    {
        static constexpr WCHAR Hex[] = L"0123456789abcdef";
        WCHAR Text[36];
        int Where = 0;

        auto Put = [&](unsigned long long Number, int Digits) {
            for (int Shift = (Digits - 1) * 4; Shift >= 0; Shift -= 4)
                Text[Where++] = Hex[(Number >> Shift) & 0xF];
        };

        Put(Value.Data1, 8);
        Text[Where++] = L'-';
        Put(Value.Data2, 4);
        Text[Where++] = L'-';
        Put(Value.Data3, 4);
        Text[Where++] = L'-';
        Put(Value.Data4[0], 2);
        Put(Value.Data4[1], 2);
        Text[Where++] = L'-';
        for (int Index = 2; Index < 8; Index++)
            Put(Value.Data4[Index], 2);
        return WindowsCreateString(Text, 36, Out);
    }

    /* One element of type Kind turned into a value of type Target, by the rules above */
    template <PT Target, PT Kind>
    HRESULT
    ConvertElement(
        const StorageOf<Kind> &Value,
        AbiOf<Target> *Out) noexcept
    {
        if constexpr (Target == Kind)
            return rt::Abi<AbiOf<Kind>>::CopyOut(Value, Out);
        else if constexpr (KindInfo<Target>::Numeric && KindInfo<Kind>::Numeric)
            return ConvertNumber(Value, Out);
        else if constexpr (Kind == PT::PropertyType_String && Target == PT::PropertyType_Guid)
            return ParseGuid(Value.Get(), Out);
        else if constexpr (Kind == PT::PropertyType_Guid && Target == PT::PropertyType_String)
            return FormatGuid(Value, Out);
        else
            return TYPE_E_TYPEMISMATCH;
    }

    template <PT Target>
    void
    FreeElements(
        AbiOf<Target> *Elements,
        UINT32 Count) noexcept
    {
        if constexpr (Target == PT::PropertyType_String)
        {
            for (UINT32 Index = 0; Index < Count; Index++)
                WindowsDeleteString(Elements[Index]);
        }
        else if constexpr (Target == PT::PropertyType_Inspectable)
        {
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                if (Elements[Index])
                    Elements[Index]->Release();
            }
        }
        CoTaskMemFree(Elements);
    }

    /*
     * The IPropertyValue getters, written once. Derived supplies Scalar<Target>(Out) and
     * Array<Target>(Count, Out), which convert from what it holds or report a mismatch.
     */
    template <class Derived>
    class PropertyValueGetters : public wf::IPropertyValue
    {
    public:
        using RtInterface = wf::IPropertyValue;

        STDMETHODIMP
        get_IsNumericScalar(
            boolean *Value) override
        {
            /* Windows answers false for every value */
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP GetUInt8(BYTE *Value) override { return Self().template Scalar<PT::PropertyType_UInt8>(Value); }
        STDMETHODIMP GetInt16(INT16 *Value) override { return Self().template Scalar<PT::PropertyType_Int16>(Value); }
        STDMETHODIMP GetUInt16(UINT16 *Value) override { return Self().template Scalar<PT::PropertyType_UInt16>(Value); }
        STDMETHODIMP GetInt32(INT32 *Value) override { return Self().template Scalar<PT::PropertyType_Int32>(Value); }
        STDMETHODIMP GetUInt32(UINT32 *Value) override { return Self().template Scalar<PT::PropertyType_UInt32>(Value); }
        STDMETHODIMP GetInt64(INT64 *Value) override { return Self().template Scalar<PT::PropertyType_Int64>(Value); }
        STDMETHODIMP GetUInt64(UINT64 *Value) override { return Self().template Scalar<PT::PropertyType_UInt64>(Value); }
        STDMETHODIMP GetSingle(FLOAT *Value) override { return Self().template Scalar<PT::PropertyType_Single>(Value); }
        STDMETHODIMP GetDouble(DOUBLE *Value) override { return Self().template Scalar<PT::PropertyType_Double>(Value); }
        STDMETHODIMP GetChar16(WCHAR *Value) override { return Self().template Scalar<PT::PropertyType_Char16>(Value); }
        STDMETHODIMP GetBoolean(boolean *Value) override { return Self().template Scalar<PT::PropertyType_Boolean>(Value); }
        STDMETHODIMP GetString(HSTRING *Value) override { return Self().template Scalar<PT::PropertyType_String>(Value); }
        STDMETHODIMP GetGuid(GUID *Value) override { return Self().template Scalar<PT::PropertyType_Guid>(Value); }
        STDMETHODIMP GetDateTime(wf::DateTime *Value) override { return Self().template Scalar<PT::PropertyType_DateTime>(Value); }
        STDMETHODIMP GetTimeSpan(wf::TimeSpan *Value) override { return Self().template Scalar<PT::PropertyType_TimeSpan>(Value); }
        STDMETHODIMP GetPoint(wf::Point *Value) override { return Self().template Scalar<PT::PropertyType_Point>(Value); }
        STDMETHODIMP GetSize(wf::Size *Value) override { return Self().template Scalar<PT::PropertyType_Size>(Value); }
        STDMETHODIMP GetRect(wf::Rect *Value) override { return Self().template Scalar<PT::PropertyType_Rect>(Value); }

        STDMETHODIMP GetUInt8Array(UINT32 *Count, BYTE **Value) override { return Self().template Array<PT::PropertyType_UInt8>(Count, Value); }
        STDMETHODIMP GetInt16Array(UINT32 *Count, INT16 **Value) override { return Self().template Array<PT::PropertyType_Int16>(Count, Value); }
        STDMETHODIMP GetUInt16Array(UINT32 *Count, UINT16 **Value) override { return Self().template Array<PT::PropertyType_UInt16>(Count, Value); }
        STDMETHODIMP GetInt32Array(UINT32 *Count, INT32 **Value) override { return Self().template Array<PT::PropertyType_Int32>(Count, Value); }
        STDMETHODIMP GetUInt32Array(UINT32 *Count, UINT32 **Value) override { return Self().template Array<PT::PropertyType_UInt32>(Count, Value); }
        STDMETHODIMP GetInt64Array(UINT32 *Count, INT64 **Value) override { return Self().template Array<PT::PropertyType_Int64>(Count, Value); }
        STDMETHODIMP GetUInt64Array(UINT32 *Count, UINT64 **Value) override { return Self().template Array<PT::PropertyType_UInt64>(Count, Value); }
        STDMETHODIMP GetSingleArray(UINT32 *Count, FLOAT **Value) override { return Self().template Array<PT::PropertyType_Single>(Count, Value); }
        STDMETHODIMP GetDoubleArray(UINT32 *Count, DOUBLE **Value) override { return Self().template Array<PT::PropertyType_Double>(Count, Value); }
        STDMETHODIMP GetChar16Array(UINT32 *Count, WCHAR **Value) override { return Self().template Array<PT::PropertyType_Char16>(Count, Value); }
        STDMETHODIMP GetBooleanArray(UINT32 *Count, boolean **Value) override { return Self().template Array<PT::PropertyType_Boolean>(Count, Value); }
        STDMETHODIMP GetStringArray(UINT32 *Count, HSTRING **Value) override { return Self().template Array<PT::PropertyType_String>(Count, Value); }
        STDMETHODIMP GetInspectableArray(UINT32 *Count, IInspectable ***Value) override { return Self().template Array<PT::PropertyType_Inspectable>(Count, Value); }
        STDMETHODIMP GetGuidArray(UINT32 *Count, GUID **Value) override { return Self().template Array<PT::PropertyType_Guid>(Count, Value); }
        STDMETHODIMP GetDateTimeArray(UINT32 *Count, wf::DateTime **Value) override { return Self().template Array<PT::PropertyType_DateTime>(Count, Value); }
        STDMETHODIMP GetTimeSpanArray(UINT32 *Count, wf::TimeSpan **Value) override { return Self().template Array<PT::PropertyType_TimeSpan>(Count, Value); }
        STDMETHODIMP GetPointArray(UINT32 *Count, wf::Point **Value) override { return Self().template Array<PT::PropertyType_Point>(Count, Value); }
        STDMETHODIMP GetSizeArray(UINT32 *Count, wf::Size **Value) override { return Self().template Array<PT::PropertyType_Size>(Count, Value); }
        STDMETHODIMP GetRectArray(UINT32 *Count, wf::Rect **Value) override { return Self().template Array<PT::PropertyType_Rect>(Count, Value); }

    private:
        Derived &Self() noexcept { return static_cast<Derived &>(*this); }
    };

    template <PT Kind>
    class ScalarValue final : public rt::Object<ScalarValue<Kind>, PropertyValueGetters<ScalarValue<Kind>>, typename KindInfo<Kind>::Reference>
    {
    public:
        /* Windows lists IWeakReferenceSource right after IPropertyValue */
        static constexpr ULONG WeakReferenceSlot = 1;

        static const wchar_t *ClassName() { return KindInfo<Kind>::ScalarName; }

        explicit ScalarValue(
            StorageOf<Kind> Value) : m_Value(std::move(Value))
        {
        }

        STDMETHODIMP
        get_Type(
            PT *Type) override
        {
            if (!Type)
                return E_POINTER;
            *Type = Kind;
            return S_OK;
        }

        STDMETHODIMP
        get_Value(
            AbiOf<Kind> *Value) override
        {
            if (!Value)
                return E_POINTER;
            return rt::Abi<AbiOf<Kind>>::CopyOut(m_Value, Value);
        }

        template <PT Target>
        HRESULT
        Scalar(
            AbiOf<Target> *Out) noexcept
        {
            if (!Out)
                return E_POINTER;
            *Out = AbiOf<Target>();
            return ConvertElement<Target, Kind>(m_Value, Out);
        }

        template <PT Target>
        HRESULT
        Array(
            UINT32 *Count,
            AbiOf<Target> **Out) noexcept
        {
            if (!Count || !Out)
                return E_POINTER;
            *Count = 0;
            *Out = nullptr;
            return TYPE_E_TYPEMISMATCH;
        }

    private:
        StorageOf<Kind> m_Value;
    };

    template <PT Kind>
    class ArrayValue final
        : public rt::Object<ArrayValue<Kind>, PropertyValueGetters<ArrayValue<Kind>>, typename KindInfo<Kind>::ReferenceArray>
    {
    public:
        /* Windows lists IWeakReferenceSource right after IPropertyValue */
        static constexpr ULONG WeakReferenceSlot = 1;

        static const wchar_t *ClassName() { return KindInfo<Kind>::ArrayName; }

        explicit ArrayValue(
            std::vector<StorageOf<Kind>> Values) : m_Values(std::move(Values))
        {
        }

        STDMETHODIMP
        get_Type(
            PT *Type) override
        {
            if (!Type)
                return E_POINTER;
            *Type = static_cast<PT>(Kind + 1024);
            return S_OK;
        }

        STDMETHODIMP
        get_Value(
            UINT32 *Count,
            AbiOf<Kind> **Values) override
        {
            return Array<Kind>(Count, Values);
        }

        template <PT Target>
        HRESULT
        Scalar(
            AbiOf<Target> *Out) noexcept
        {
            if (!Out)
                return E_POINTER;
            *Out = AbiOf<Target>();
            return TYPE_E_TYPEMISMATCH;
        }

        /* Converts every element, or none: a failed element frees what was made and reports zero */
        template <PT Target>
        HRESULT
        Array(
            UINT32 *Count,
            AbiOf<Target> **Out) noexcept
        {
            if (!Count || !Out)
                return E_POINTER;
            *Count = 0;
            *Out = nullptr;

            if constexpr (Target != Kind && !(KindInfo<Target>::Numeric && KindInfo<Kind>::Numeric) &&
                          !(Kind == PT::PropertyType_String && Target == PT::PropertyType_Guid) &&
                          !(Kind == PT::PropertyType_Guid && Target == PT::PropertyType_String))
            {
                return TYPE_E_TYPEMISMATCH;
            }
            else
            {
                const UINT32 Total = static_cast<UINT32>(m_Values.size());
                auto *Elements = static_cast<AbiOf<Target> *>(CoTaskMemAlloc((Total ? Total : 1) * sizeof(AbiOf<Target>)));
                if (!Elements)
                    return E_OUTOFMEMORY;

                for (UINT32 Index = 0; Index < Total; Index++)
                {
                    Elements[Index] = AbiOf<Target>();
                    const HRESULT Status = ConvertElement<Target, Kind>(m_Values[Index], &Elements[Index]);
                    if (FAILED(Status))
                    {
                        FreeElements<Target>(Elements, Index);
                        return Status;
                    }
                }
                *Count = Total;
                *Out = Elements;
                return S_OK;
            }
        }

    private:
        std::vector<StorageOf<Kind>> m_Values;
    };

    template <PT Kind>
    HRESULT
    BoxScalar(
        AbiOf<Kind> Value,
        IInspectable **Out) noexcept
    {
        if (!Out)
            return E_POINTER;
        *Out = nullptr;

        StorageOf<Kind> Stored;
        const HRESULT Status = rt::Abi<AbiOf<Kind>>::Store(Value, Stored);
        if (FAILED(Status))
            return Status;
        return rt::MakeAs<IInspectable>(new (std::nothrow) ScalarValue<Kind>(std::move(Stored)), Out);
    }

    template <PT Kind>
    HRESULT
    BoxArray(
        UINT32 Count,
        AbiOf<Kind> *Values,
        IInspectable **Out) noexcept
    {
        if (!Out)
            return E_POINTER;
        *Out = nullptr;
        if (Count && !Values)
            return E_INVALIDARG;

        try
        {
            std::vector<StorageOf<Kind>> Stored(Count);
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                const HRESULT Status = rt::Abi<AbiOf<Kind>>::Store(Values[Index], Stored[Index]);
                if (FAILED(Status))
                    return Status;
            }
            return rt::MakeAs<IInspectable>(new (std::nothrow) ArrayValue<Kind>(std::move(Stored)), Out);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    class PropertyValueStatics final : public rt::ActivationFactory<PropertyValueStatics, wf::IPropertyValueStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.PropertyValue"; }

        /* Unlike the other factories, this one names its class and refuses activation as an unknown class */
        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *Name) override
        {
            return rt::MakeString(ClassName(), Name);
        }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return CLASS_E_CLASSNOTAVAILABLE;
        }

        STDMETHODIMP
        CreateEmpty(
            IInspectable **Value) override
        {
            /* An empty value is a null reference */
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP CreateUInt8(BYTE Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_UInt8>(Value, Out); }
        STDMETHODIMP CreateInt16(INT16 Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Int16>(Value, Out); }
        STDMETHODIMP CreateUInt16(UINT16 Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_UInt16>(Value, Out); }
        STDMETHODIMP CreateInt32(INT32 Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Int32>(Value, Out); }
        STDMETHODIMP CreateUInt32(UINT32 Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_UInt32>(Value, Out); }
        STDMETHODIMP CreateInt64(INT64 Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Int64>(Value, Out); }
        STDMETHODIMP CreateUInt64(UINT64 Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_UInt64>(Value, Out); }
        STDMETHODIMP CreateSingle(FLOAT Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Single>(Value, Out); }
        STDMETHODIMP CreateDouble(DOUBLE Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Double>(Value, Out); }
        STDMETHODIMP CreateChar16(WCHAR Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Char16>(Value, Out); }
        STDMETHODIMP CreateBoolean(boolean Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Boolean>(Value, Out); }
        STDMETHODIMP CreateString(HSTRING Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_String>(Value, Out); }
        STDMETHODIMP CreateGuid(GUID Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Guid>(Value, Out); }
        STDMETHODIMP CreateDateTime(wf::DateTime Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_DateTime>(Value, Out); }
        STDMETHODIMP CreateTimeSpan(wf::TimeSpan Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_TimeSpan>(Value, Out); }
        STDMETHODIMP CreatePoint(wf::Point Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Point>(Value, Out); }
        STDMETHODIMP CreateSize(wf::Size Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Size>(Value, Out); }
        STDMETHODIMP CreateRect(wf::Rect Value, IInspectable **Out) override { return BoxScalar<PT::PropertyType_Rect>(Value, Out); }

        /* Not boxed: the object itself is the value */
        STDMETHODIMP
        CreateInspectable(
            IInspectable *Value,
            IInspectable **Out) override
        {
            if (!Value)
                return E_INVALIDARG;
            if (!Out)
                return E_POINTER;
            Value->AddRef();
            *Out = Value;
            return S_OK;
        }

        STDMETHODIMP CreateUInt8Array(UINT32 Count, BYTE *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_UInt8>(Count, Values, Out); }
        STDMETHODIMP CreateInt16Array(UINT32 Count, INT16 *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Int16>(Count, Values, Out); }
        STDMETHODIMP CreateUInt16Array(UINT32 Count, UINT16 *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_UInt16>(Count, Values, Out); }
        STDMETHODIMP CreateInt32Array(UINT32 Count, INT32 *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Int32>(Count, Values, Out); }
        STDMETHODIMP CreateUInt32Array(UINT32 Count, UINT32 *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_UInt32>(Count, Values, Out); }
        STDMETHODIMP CreateInt64Array(UINT32 Count, INT64 *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Int64>(Count, Values, Out); }
        STDMETHODIMP CreateUInt64Array(UINT32 Count, UINT64 *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_UInt64>(Count, Values, Out); }
        STDMETHODIMP CreateSingleArray(UINT32 Count, FLOAT *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Single>(Count, Values, Out); }
        STDMETHODIMP CreateDoubleArray(UINT32 Count, DOUBLE *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Double>(Count, Values, Out); }
        STDMETHODIMP CreateChar16Array(UINT32 Count, WCHAR *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Char16>(Count, Values, Out); }
        STDMETHODIMP CreateBooleanArray(UINT32 Count, boolean *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Boolean>(Count, Values, Out); }
        STDMETHODIMP CreateStringArray(UINT32 Count, HSTRING *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_String>(Count, Values, Out); }
        STDMETHODIMP CreateInspectableArray(UINT32 Count, IInspectable **Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Inspectable>(Count, Values, Out); }
        STDMETHODIMP CreateGuidArray(UINT32 Count, GUID *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Guid>(Count, Values, Out); }
        STDMETHODIMP CreateDateTimeArray(UINT32 Count, wf::DateTime *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_DateTime>(Count, Values, Out); }
        STDMETHODIMP CreateTimeSpanArray(UINT32 Count, wf::TimeSpan *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_TimeSpan>(Count, Values, Out); }
        STDMETHODIMP CreatePointArray(UINT32 Count, wf::Point *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Point>(Count, Values, Out); }
        STDMETHODIMP CreateSizeArray(UINT32 Count, wf::Size *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Size>(Count, Values, Out); }
        STDMETHODIMP CreateRectArray(UINT32 Count, wf::Rect *Values, IInspectable **Out) override { return BoxArray<PT::PropertyType_Rect>(Count, Values, Out); }
    };
}

HRESULT
WtCreatePropertyValueFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PropertyValueStatics>(Factory);
}
