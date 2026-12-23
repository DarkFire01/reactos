/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Music, video, image and document properties and the extra property bag of storage items
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <shobjidl.h>
#include <propsys.h>
#include <propvarutil.h>
#include <rt/collections.hpp>

#include <algorithm>

/* Property system lookups propsys exports but this propsys.h does not declare */
extern "C"
{
    DECLSPEC_IMPORT HRESULT WINAPI PSGetPropertyKeyFromName(_In_ PCWSTR Name, _Out_ PROPERTYKEY *Key);
    DECLSPEC_IMPORT HRESULT WINAPI PSGetNameFromPropertyKey(_In_ REFPROPERTYKEY Key, _Outptr_ PWSTR *Name);
    DECLSPEC_IMPORT HRESULT WINAPI PSGetPropertyDescriptionByName(_In_ PCWSTR Name, _In_ REFIID Iid, _Outptr_ void **Object);
}

/* Windows.Storage.Provider.IStorageProviderPropertyCapabilities */
struct __declspec(uuid("658d2f0e-63b7-4567-acf9-51abe301dda5")) __declspec(novtable) IWsProviderPropertyCapabilities : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE IsPropertySupported(HSTRING Name, boolean *Supported) = 0;
};

/* The sync root manager the property capabilities of a cloud provider come from; only the slot used here is named */
struct __declspec(uuid("692d40a4-efa1-4089-88f8-15fd6f5f8b64")) __declspec(novtable) IWsSyncRootManager : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Slot3() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot4() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot5() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot9() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot10() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot11() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProviderCapabilities(PCWSTR ProviderId, REFIID Iid, void **Object) = 0;
};

namespace
{
    using Pair = wfc::IKeyValuePair<HSTRING, IInspectable *>;
    using MusicOperation = wf::IAsyncOperation<wsfp::MusicProperties *>;
    using VideoOperation = wf::IAsyncOperation<wsfp::VideoProperties *>;
    using ImageOperation = wf::IAsyncOperation<wsfp::ImageProperties *>;
    using DocumentOperation = wf::IAsyncOperation<wsfp::DocumentProperties *>;
}

template <>
struct rt::InterfaceName<Pair>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IKeyValuePair`2<String, Object>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<Pair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>";
};

template <>
struct rt::InterfaceName<wfc::IIterable<Pair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>";
};

template <>
struct rt::InterfaceName<wfc::IMapView<HSTRING, IInspectable *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IMapView`2<String, Object>";
};

template <>
struct rt::InterfaceName<wfc::IMapChangedEventArgs<HSTRING>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>";
};

template <>
struct rt::InterfaceName<MusicOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.MusicProperties>";
};

template <>
struct rt::InterfaceName<VideoOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.VideoProperties>";
};

template <>
struct rt::InterfaceName<ImageOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.ImageProperties>";
};

template <>
struct rt::InterfaceName<DocumentOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.DocumentProperties>";
};

namespace
{
    /* WINCODEC_ERR_PROPERTYNOTSUPPORTED, a value the property handlers can report */
    constexpr HRESULT PropertyNotSupported = static_cast<HRESULT>(0x88982F41);

    const CLSID CLSID_WsSyncRootManager = { 0xf324e4f9, 0x8496, 0x40b2, { 0xa1, 0xff, 0x96, 0x17, 0xc1, 0xc9, 0xaf, 0xfe } };

    constexpr GUID FmtSummary = { 0xf29f85e0, 0x4ff9, 0x1068, { 0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9 } };
    constexpr GUID FmtMusic = { 0x56a3372e, 0xce9c, 0x11d2, { 0x9f, 0x0e, 0x00, 0x60, 0x97, 0xc6, 0x86, 0xf6 } };
    constexpr GUID FmtMedia = { 0x64440492, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } };
    constexpr GUID FmtAudio = { 0x64440490, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } };
    constexpr GUID FmtVideo = { 0x64440491, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } };
    constexpr GUID FmtImage = { 0x6444048f, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } };
    constexpr GUID FmtPhoto = { 0x14b81da1, 0x0135, 0x4d31, { 0x96, 0xd9, 0x6c, 0xbf, 0xc9, 0x67, 0x1a, 0x99 } };

    constexpr PROPERTYKEY KeyTitle = { FmtSummary, 2 };
    constexpr PROPERTYKEY KeyAuthor = { FmtSummary, 4 };
    constexpr PROPERTYKEY KeyKeywords = { FmtSummary, 5 };
    constexpr PROPERTYKEY KeyComment = { FmtSummary, 6 };
    constexpr PROPERTYKEY KeyRating = { FmtMedia, 9 };
    constexpr PROPERTYKEY KeyComposer = { FmtMedia, 19 };
    constexpr PROPERTYKEY KeyDirector = { FmtMedia, 20 };
    constexpr PROPERTYKEY KeyProducer = { FmtMedia, 22 };
    constexpr PROPERTYKEY KeyWriter = { FmtMedia, 23 };
    constexpr PROPERTYKEY KeyPublisher = { FmtMedia, 30 };
    constexpr PROPERTYKEY KeyAlbumTitle = { FmtMusic, 4 };
    constexpr PROPERTYKEY KeyYear = { FmtMusic, 5 };
    constexpr PROPERTYKEY KeyTrackNumber = { FmtMusic, 7 };
    constexpr PROPERTYKEY KeyGenre = { FmtMusic, 11 };
    constexpr PROPERTYKEY KeyAlbumArtist = { FmtMusic, 13 };
    constexpr PROPERTYKEY KeyConductor = { FmtMusic, 36 };
    constexpr PROPERTYKEY KeySubtitle = { FmtMusic, 38 };
    constexpr PROPERTYKEY KeyDisplayArtist = { { 0xfd122953, 0xfa93, 0x4ef7, { 0x92, 0xc3, 0x04, 0xc9, 0x46, 0xb2, 0xf7, 0xc8 } }, 100 };
    constexpr PROPERTYKEY KeyDuration = { FmtAudio, 3 };
    constexpr PROPERTYKEY KeyAudioBitrate = { FmtAudio, 4 };
    constexpr PROPERTYKEY KeyFrameWidth = { FmtVideo, 3 };
    constexpr PROPERTYKEY KeyFrameHeight = { FmtVideo, 4 };
    constexpr PROPERTYKEY KeyVideoBitrate = { FmtVideo, 43 };
    constexpr PROPERTYKEY KeyVideoOrientation = { FmtVideo, 99 };
    constexpr PROPERTYKEY KeyImageWidth = { FmtImage, 3 };
    constexpr PROPERTYKEY KeyImageHeight = { FmtImage, 4 };
    constexpr PROPERTYKEY KeyCameraMaker = { FmtPhoto, 271 };
    constexpr PROPERTYKEY KeyCameraModel = { FmtPhoto, 272 };
    constexpr PROPERTYKEY KeyPhotoOrientation = { FmtPhoto, 274 };
    constexpr PROPERTYKEY KeyDateTaken = { FmtPhoto, 36867 };
    constexpr PROPERTYKEY KeyLatitude = { { 0x0f55cde2, 0x4f49, 0x450d, { 0x92, 0xc1, 0xdc, 0xd1, 0x63, 0x01, 0xb1, 0xb7 } }, 100 };
    constexpr PROPERTYKEY KeyLongitude = { { 0x4679c1b5, 0x844d, 0x4590, { 0xba, 0xf5, 0xf3, 0x22, 0x23, 0x1f, 0x1b, 0x81 } }, 100 };
    constexpr PROPERTYKEY KeyPeopleNames = { { 0xe8309b6e, 0x084c, 0x49b4, { 0xb1, 0xfc, 0x90, 0xa8, 0x03, 0x31, 0xb6, 0x38 } }, 100 };

    /* What each typed properties object reads up front */
    constexpr PROPERTYKEY DocumentKeys[] = { KeyAuthor, KeyTitle, KeyKeywords, KeyComment };

    constexpr PROPERTYKEY ImageKeys[] = { KeyRating,     KeyKeywords,   KeyDateTaken,   KeyImageHeight, KeyImageWidth,       KeyTitle,
                                          KeyLatitude,   KeyLongitude,  KeyCameraMaker, KeyCameraModel, KeyPhotoOrientation, KeyPeopleNames };

    constexpr PROPERTYKEY MusicKeys[] = { KeyAlbumTitle, KeyDisplayArtist, KeyGenre,     KeyTrackNumber, KeyTitle,    KeyRating,
                                          KeyDuration,   KeyAudioBitrate,  KeyAlbumArtist, KeyComposer,  KeyConductor, KeySubtitle,
                                          KeyProducer,   KeyPublisher,     KeyWriter,    KeyYear };

    constexpr PROPERTYKEY VideoKeys[] = { KeyRating,  KeyKeywords, KeyFrameHeight, KeyFrameWidth,   KeyDuration, KeyLatitude,
                                          KeyLongitude, KeyTitle,  KeySubtitle,    KeyProducer,     KeyPublisher, KeyWriter,
                                          KeyYear,    KeyVideoBitrate, KeyDirector, KeyVideoOrientation };

    bool
    SameKey(
        _In_ const PROPERTYKEY &Left,
        _In_ const PROPERTYKEY &Right) noexcept
    {
        return Left.pid == Right.pid && IsEqualGUID(Left.fmtid, Right.fmtid);
    }

    /* A canonical name or a "{fmtid} pid" string, as the property system resolves it */
    HRESULT
    KeyFromName(
        _In_ HSTRING Name,
        _Out_ PROPERTYKEY *Key) noexcept
    {
        const PCWSTR Text = WindowsGetStringRawBuffer(Name, nullptr);
        HRESULT Status = PSPropertyKeyFromString(Text, Key);
        if (FAILED(Status))
            Status = PSGetPropertyKeyFromName(Text, Key);
        return Status;
    }

    HRESULT
    NameFromKey(
        _In_ const PROPERTYKEY &Key,
        _Out_ rt::String *Name) noexcept
    {
        PWSTR Canonical = nullptr;
        WCHAR Text[64];

        if (SUCCEEDED(PSGetNameFromPropertyKey(Key, &Canonical)))
        {
            const HRESULT Status = Name->Set(Canonical);
            CoTaskMemFree(Canonical);
            return Status;
        }
        const HRESULT Status = PSStringFromPropertyKey(Key, Text, ARRAYSIZE(Text));
        return FAILED(Status) ? Status : Name->Set(Text);
    }

    /* Property errors become argument and access errors, naming the property */
    HRESULT
    PropertyError(
        _In_ HRESULT Status,
        _In_opt_ HSTRING Name) noexcept
    {
        const PCWSTR Text = Name ? WindowsGetStringRawBuffer(Name, nullptr) : nullptr;
        HRESULT Result = Status;

        switch (Status)
        {
            case TYPE_E_ELEMENTNOTFOUND:
            case TYPE_E_TYPEMISMATCH:
            case TYPE_E_OUTOFBOUNDS:
            case PropertyNotSupported:
                Result = E_INVALIDARG;
                break;
            case STG_E_ACCESSDENIED:
                Result = E_ACCESSDENIED;
                break;
            default:
                break;
        }
        if (Result != Status && Text && *Text)
            WsReportError(Result, Text);
        return WsConvertFileError(Result);
    }

    HRESULT
    ValueStatics(
        _Outptr_ wf::IPropertyValueStatics **Statics) noexcept
    {
        const rt::StringReference Name(L"Windows.Foundation.PropertyValue");
        return RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), reinterpret_cast<void **>(Statics));
    }

    HRESULT
    MakeHString(
        _In_opt_ PCWSTR Text,
        _In_ UINT32 Length,
        _Out_ HSTRING *Value) noexcept
    {
        return WindowsCreateString(Text, Text ? Length : 0, Value);
    }

    /* Boxes a string list as a String[] */
    HRESULT
    BoxStrings(
        _In_ wf::IPropertyValueStatics *Statics,
        _In_ const PROPVARIANT &Value,
        _Outptr_ IInspectable **Box) noexcept
    {
        const bool Wide = Value.vt == (VT_VECTOR | VT_LPWSTR);
        const ULONG Count = Wide ? Value.calpwstr.cElems : Value.cabstr.cElems;
        std::vector<HSTRING> Strings;
        HRESULT Status = S_OK;

        try
        {
            Strings.assign(Count, nullptr);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        for (ULONG Index = 0; Index < Count && SUCCEEDED(Status); Index++)
        {
            if (Wide)
            {
                const PCWSTR Text = Value.calpwstr.pElems[Index];
                Status = MakeHString(Text, Text ? static_cast<UINT32>(wcslen(Text)) : 0, &Strings[Index]);
            }
            else
            {
                const BSTR Text = Value.cabstr.pElems[Index];
                Status = MakeHString(Text, SysStringLen(Text), &Strings[Index]);
            }
        }
        if (SUCCEEDED(Status))
            Status = Statics->CreateStringArray(Count, Strings.data(), Box);
        for (HSTRING String : Strings)
            WindowsDeleteString(String);
        return Status;
    }

    /* A PROPVARIANT as a Windows.Foundation.PropertyValue; empty values box to null */
    HRESULT
    BoxValue(
        _In_ const PROPVARIANT &Value,
        _Outptr_result_maybenull_ IInspectable **Box) noexcept
    {
        rt::ComPtr<wf::IPropertyValueStatics> Statics;

        *Box = nullptr;
        if (Value.vt == VT_EMPTY || Value.vt == VT_NULL)
            return S_OK;
        HRESULT Status = ValueStatics(Statics.Put());
        if (FAILED(Status))
            return Status;

        switch (Value.vt)
        {
            case VT_UI1:
                return Statics->CreateUInt8(Value.bVal, Box);
            case VT_I1:
                return Statics->CreateInt16(Value.cVal, Box);
            case VT_I2:
                return Statics->CreateInt16(Value.iVal, Box);
            case VT_UI2:
                return Statics->CreateUInt16(Value.uiVal, Box);
            case VT_I4:
            case VT_INT:
                return Statics->CreateInt32(Value.lVal, Box);
            case VT_UI4:
            case VT_UINT:
                return Statics->CreateUInt32(Value.ulVal, Box);
            case VT_I8:
                return Statics->CreateInt64(Value.hVal.QuadPart, Box);
            case VT_UI8:
                return Statics->CreateUInt64(Value.uhVal.QuadPart, Box);
            case VT_R4:
                return Statics->CreateSingle(Value.fltVal, Box);
            case VT_R8:
                return Statics->CreateDouble(Value.dblVal, Box);
            case VT_BOOL:
                return Statics->CreateBoolean(Value.boolVal != VARIANT_FALSE, Box);
            case VT_CLSID:
                return Value.puuid ? Statics->CreateGuid(*Value.puuid, Box) : E_INVALIDARG;
            case VT_FILETIME:
            {
                wf::DateTime Time = {};
                Status = WsFileTimeToDateTime(Value.filetime, &Time);
                return FAILED(Status) ? Status : Statics->CreateDateTime(Time, Box);
            }
            case VT_LPWSTR:
            case VT_BSTR:
            {
                rt::String Text;
                if (Value.vt == VT_LPWSTR)
                    Status = MakeHString(Value.pwszVal, Value.pwszVal ? static_cast<UINT32>(wcslen(Value.pwszVal)) : 0, Text.Put());
                else
                    Status = MakeHString(Value.bstrVal, SysStringLen(Value.bstrVal), Text.Put());
                return FAILED(Status) ? Status : Statics->CreateString(Text.Get(), Box);
            }
            case VT_VECTOR | VT_LPWSTR:
            case VT_VECTOR | VT_BSTR:
                return BoxStrings(Statics.Get(), Value, Box);
            case VT_VECTOR | VT_UI1:
                return Statics->CreateUInt8Array(Value.caub.cElems, Value.caub.pElems, Box);
            case VT_VECTOR | VT_I2:
                return Statics->CreateInt16Array(Value.cai.cElems, reinterpret_cast<INT16 *>(Value.cai.pElems), Box);
            case VT_VECTOR | VT_UI2:
                return Statics->CreateUInt16Array(Value.caui.cElems, reinterpret_cast<UINT16 *>(Value.caui.pElems), Box);
            case VT_VECTOR | VT_I4:
                return Statics->CreateInt32Array(Value.cal.cElems, reinterpret_cast<INT32 *>(Value.cal.pElems), Box);
            case VT_VECTOR | VT_UI4:
                return Statics->CreateUInt32Array(Value.caul.cElems, reinterpret_cast<UINT32 *>(Value.caul.pElems), Box);
            case VT_VECTOR | VT_I8:
                return Statics->CreateInt64Array(Value.cah.cElems, reinterpret_cast<INT64 *>(Value.cah.pElems), Box);
            case VT_VECTOR | VT_UI8:
                return Statics->CreateUInt64Array(Value.cauh.cElems, reinterpret_cast<UINT64 *>(Value.cauh.pElems), Box);
            case VT_VECTOR | VT_R4:
                return Statics->CreateSingleArray(Value.caflt.cElems, Value.caflt.pElems, Box);
            case VT_VECTOR | VT_R8:
                return Statics->CreateDoubleArray(Value.cadbl.cElems, Value.cadbl.pElems, Box);
            case VT_VECTOR | VT_CLSID:
                return Statics->CreateGuidArray(Value.cauuid.cElems, Value.cauuid.pElems, Box);
            case VT_VECTOR | VT_BOOL:
            {
                std::vector<boolean> Flags;
                try
                {
                    Flags.resize(Value.cabool.cElems);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                for (ULONG Index = 0; Index < Value.cabool.cElems; Index++)
                    Flags[Index] = Value.cabool.pElems[Index] != VARIANT_FALSE;
                return Statics->CreateBooleanArray(Value.cabool.cElems, Flags.data(), Box);
            }
            case VT_VECTOR | VT_FILETIME:
            {
                std::vector<wf::DateTime> Times;
                try
                {
                    Times.resize(Value.cafiletime.cElems);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                for (ULONG Index = 0; Index < Value.cafiletime.cElems && SUCCEEDED(Status); Index++)
                    Status = WsFileTimeToDateTime(Value.cafiletime.pElems[Index], &Times[Index]);
                return FAILED(Status) ? Status : Statics->CreateDateTimeArray(Value.cafiletime.cElems, Times.data(), Box);
            }
            default:
                return TYPE_E_TYPEMISMATCH;
        }
    }

    /* Hands an array the property value allocated over to a PROPVARIANT vector */
    template <class T>
    VOID
    TakeVector(
        _In_ VARTYPE Type,
        _In_ UINT32 Count,
        _In_opt_ T *Items,
        _Out_ PROPVARIANT *Value) noexcept
    {
        Value->vt = static_cast<VARTYPE>(VT_VECTOR | Type);
        Value->caub.cElems = Count;
        Value->caub.pElems = reinterpret_cast<UCHAR *>(Items);
    }

    HRESULT
    UnboxStrings(
        _In_ wf::IPropertyValue *Box,
        _Out_ PROPVARIANT *Value) noexcept
    {
        UINT32 Count = 0;
        HSTRING *Strings = nullptr;
        std::vector<PCWSTR> Texts;

        HRESULT Status = Box->GetStringArray(&Count, &Strings);
        if (FAILED(Status))
            return Status;
        try
        {
            Texts.resize(Count);
            for (UINT32 Index = 0; Index < Count; Index++)
                Texts[Index] = WindowsGetStringRawBuffer(Strings[Index], nullptr);
            Status = InitPropVariantFromStringVector(Texts.data(), Count, Value);
        }
        catch (...)
        {
            Status = E_OUTOFMEMORY;
        }
        for (UINT32 Index = 0; Index < Count; Index++)
            WindowsDeleteString(Strings[Index]);
        CoTaskMemFree(Strings);
        return Status;
    }

    /* The PROPVARIANT a boxed value stands for; null becomes VT_EMPTY */
    HRESULT
    UnboxValue(
        _In_opt_ IInspectable *Box,
        _Out_ PROPVARIANT *Value) noexcept
    {
        rt::ComPtr<wf::IPropertyValue> Property;
        wf::PropertyType Type = wf::PropertyType_Empty;
        UINT32 Count = 0;
        HRESULT Status;

        PropVariantInit(Value);
        if (!Box)
            return S_OK;
        if (FAILED(Box->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid())))
            return TYPE_E_TYPEMISMATCH;
        Status = Property->get_Type(&Type);
        if (FAILED(Status))
            return Status;

        switch (Type)
        {
            case wf::PropertyType_Empty:
                return S_OK;
            case wf::PropertyType_UInt8:
                Value->vt = VT_UI1;
                return Property->GetUInt8(&Value->bVal);
            case wf::PropertyType_Int16:
                Value->vt = VT_I2;
                return Property->GetInt16(&Value->iVal);
            case wf::PropertyType_UInt16:
                Value->vt = VT_UI2;
                return Property->GetUInt16(&Value->uiVal);
            case wf::PropertyType_Char16:
            {
                WCHAR Character = 0;
                Status = Property->GetChar16(&Character);
                Value->vt = VT_UI2;
                Value->uiVal = Character;
                return Status;
            }
            case wf::PropertyType_Int32:
                Value->vt = VT_I4;
                return Property->GetInt32(reinterpret_cast<INT32 *>(&Value->lVal));
            case wf::PropertyType_UInt32:
                Value->vt = VT_UI4;
                return Property->GetUInt32(reinterpret_cast<UINT32 *>(&Value->ulVal));
            case wf::PropertyType_Int64:
                Value->vt = VT_I8;
                return Property->GetInt64(&Value->hVal.QuadPart);
            case wf::PropertyType_UInt64:
                Value->vt = VT_UI8;
                return Property->GetUInt64(&Value->uhVal.QuadPart);
            case wf::PropertyType_Single:
                Value->vt = VT_R4;
                return Property->GetSingle(&Value->fltVal);
            case wf::PropertyType_Double:
                Value->vt = VT_R8;
                return Property->GetDouble(&Value->dblVal);
            case wf::PropertyType_Boolean:
            {
                boolean Flag = FALSE;
                Status = Property->GetBoolean(&Flag);
                Value->vt = VT_BOOL;
                Value->boolVal = Flag ? VARIANT_TRUE : VARIANT_FALSE;
                return Status;
            }
            case wf::PropertyType_String:
            {
                rt::String Text;
                Status = Property->GetString(Text.Put());
                return FAILED(Status) ? Status : InitPropVariantFromString(WindowsGetStringRawBuffer(Text.Get(), nullptr), Value);
            }
            case wf::PropertyType_Guid:
            {
                GUID Id = {};
                Status = Property->GetGuid(&Id);
                return FAILED(Status) ? Status : InitPropVariantFromCLSID(Id, Value);
            }
            case wf::PropertyType_DateTime:
            {
                wf::DateTime Time = {};
                Status = Property->GetDateTime(&Time);
                if (FAILED(Status))
                    return Status;
                Value->vt = VT_FILETIME;
                Value->filetime.dwLowDateTime = static_cast<DWORD>(Time.UniversalTime);
                Value->filetime.dwHighDateTime = static_cast<DWORD>(static_cast<UINT64>(Time.UniversalTime) >> 32);
                return S_OK;
            }
            case wf::PropertyType_TimeSpan:
            {
                wf::TimeSpan Span = {};
                Status = Property->GetTimeSpan(&Span);
                Value->vt = VT_UI8;
                Value->uhVal.QuadPart = static_cast<ULONGLONG>(Span.Duration);
                return Status;
            }
            case wf::PropertyType_StringArray:
                return UnboxStrings(Property.Get(), Value);
            case wf::PropertyType_UInt8Array:
            {
                BYTE *Items = nullptr;
                Status = Property->GetUInt8Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_UI1, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_Int16Array:
            {
                INT16 *Items = nullptr;
                Status = Property->GetInt16Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_I2, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_UInt16Array:
            {
                UINT16 *Items = nullptr;
                Status = Property->GetUInt16Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_UI2, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_Int32Array:
            {
                INT32 *Items = nullptr;
                Status = Property->GetInt32Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_I4, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_UInt32Array:
            {
                UINT32 *Items = nullptr;
                Status = Property->GetUInt32Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_UI4, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_Int64Array:
            {
                INT64 *Items = nullptr;
                Status = Property->GetInt64Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_I8, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_UInt64Array:
            {
                UINT64 *Items = nullptr;
                Status = Property->GetUInt64Array(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_UI8, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_SingleArray:
            {
                FLOAT *Items = nullptr;
                Status = Property->GetSingleArray(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_R4, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_DoubleArray:
            {
                DOUBLE *Items = nullptr;
                Status = Property->GetDoubleArray(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_R8, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_GuidArray:
            {
                GUID *Items = nullptr;
                Status = Property->GetGuidArray(&Count, &Items);
                if (SUCCEEDED(Status))
                    TakeVector(VT_CLSID, Count, Items, Value);
                return Status;
            }
            case wf::PropertyType_BooleanArray:
            {
                boolean *Items = nullptr;
                Status = Property->GetBooleanArray(&Count, &Items);
                if (FAILED(Status))
                    return Status;
                VARIANT_BOOL *Flags = static_cast<VARIANT_BOOL *>(CoTaskMemAlloc(sizeof(*Flags) * (Count ? Count : 1)));
                if (Flags)
                {
                    for (UINT32 Index = 0; Index < Count; Index++)
                        Flags[Index] = Items[Index] ? VARIANT_TRUE : VARIANT_FALSE;
                    TakeVector(VT_BOOL, Count, Flags, Value);
                }
                CoTaskMemFree(Items);
                return Flags ? S_OK : E_OUTOFMEMORY;
            }
            case wf::PropertyType_DateTimeArray:
            {
                wf::DateTime *Items = nullptr;
                Status = Property->GetDateTimeArray(&Count, &Items);
                if (FAILED(Status))
                    return Status;
                FILETIME *Times = static_cast<FILETIME *>(CoTaskMemAlloc(sizeof(*Times) * (Count ? Count : 1)));
                if (Times)
                {
                    for (UINT32 Index = 0; Index < Count; Index++)
                    {
                        Times[Index].dwLowDateTime = static_cast<DWORD>(Items[Index].UniversalTime);
                        Times[Index].dwHighDateTime = static_cast<DWORD>(static_cast<UINT64>(Items[Index].UniversalTime) >> 32);
                    }
                    TakeVector(VT_FILETIME, Count, Times, Value);
                }
                CoTaskMemFree(Items);
                return Times ? S_OK : E_OUTOFMEMORY;
            }
            default:
                return TYPE_E_TYPEMISMATCH;
        }
    }

    /* The strings of a single or multi-valued string property */
    HRESULT
    StringsOf(
        _In_ const PROPVARIANT &Value,
        _Out_ std::vector<std::wstring> *Strings)
    {
        Strings->clear();
        if (Value.vt == (VT_VECTOR | VT_LPWSTR))
        {
            for (ULONG Index = 0; Index < Value.calpwstr.cElems; Index++)
                Strings->emplace_back(Value.calpwstr.pElems[Index] ? Value.calpwstr.pElems[Index] : L"");
        }
        else if (Value.vt == (VT_VECTOR | VT_BSTR))
        {
            for (ULONG Index = 0; Index < Value.cabstr.cElems; Index++)
                Strings->emplace_back(Value.cabstr.pElems[Index], SysStringLen(Value.cabstr.pElems[Index]));
        }
        else if (Value.vt == VT_LPWSTR)
        {
            Strings->emplace_back(Value.pwszVal ? Value.pwszVal : L"");
        }
        else if (Value.vt == VT_BSTR)
        {
            Strings->emplace_back(Value.bstrVal, SysStringLen(Value.bstrVal));
        }
        else if (Value.vt != VT_EMPTY && Value.vt != VT_NULL)
        {
            PWSTR Text = nullptr;
            const HRESULT Status = PropVariantToStringAlloc(Value, &Text);
            if (FAILED(Status))
                return Status;
            Strings->emplace_back(Text);
            CoTaskMemFree(Text);
        }
        return S_OK;
    }

    /*
     * The in-memory property store a properties object reads and writes. Changes stay here until Commit
     * writes them to the item, as the transacted store of the shell does.
     */
    class PropertyBag
    {
    public:
        explicit PropertyBag(
            _In_ std::wstring Path) noexcept : m_Path(std::move(Path))
        {
        }

        PropertyBag(const PropertyBag &) = delete;
        PropertyBag &operator=(const PropertyBag &) = delete;

        ~PropertyBag()
        {
            for (Entry &Item : m_Entries)
                PropVariantClear(&Item.Value);
        }

        /* Reads Keys from the item; keys it has no value for stay empty */
        HRESULT
        Load(
            _In_reads_(Count) const PROPERTYKEY *Keys,
            _In_ UINT Count) noexcept
        {
            rt::ComPtr<IShellItem2> Item;
            rt::ComPtr<IPropertyStore> Store;

            if (!Count)
                return S_OK;
            HRESULT Status = SHCreateItemFromParsingName(m_Path.c_str(), nullptr, __uuidof(IShellItem2), Item.PutVoid());
            if (SUCCEEDED(Status))
                Status = Item->GetPropertyStoreForKeys(Keys, Count, GPS_BESTEFFORT, __uuidof(IPropertyStore), Store.PutVoid());
            if (FAILED(Status))
                return Status;

            std::scoped_lock Lock(m_Lock);
            for (UINT Index = 0; Index < Count; Index++)
            {
                PROPVARIANT Value;
                PropVariantInit(&Value);
                if (SUCCEEDED(Store->GetValue(Keys[Index], &Value)) && Value.vt != VT_EMPTY)
                {
                    Status = Place(Keys[Index], Value, false, nullptr);
                    if (FAILED(Status))
                    {
                        PropVariantClear(&Value);
                        return Status;
                    }
                }
                else
                {
                    PropVariantClear(&Value);
                }
            }
            return S_OK;
        }

        /* A copy of the value of Key, VT_EMPTY when there is none */
        HRESULT
        Get(
            _In_ const PROPERTYKEY &Key,
            _Out_ PROPVARIANT *Value) noexcept
        {
            PropVariantInit(Value);
            std::scoped_lock Lock(m_Lock);
            const Entry *Found = Find(Key);
            return Found ? PropVariantCopy(Value, &Found->Value) : S_OK;
        }

        /* Stores a copy of Value as a change */
        HRESULT
        Set(
            _In_ const PROPERTYKEY &Key,
            _In_ const PROPVARIANT &Value,
            _Out_opt_ bool *Replaced) noexcept
        {
            PROPVARIANT Copy;
            HRESULT Status = PropVariantCopy(&Copy, &Value);
            if (FAILED(Status))
                return Status;

            std::scoped_lock Lock(m_Lock);
            Status = Place(Key, Copy, true, Replaced);
            if (FAILED(Status))
                PropVariantClear(&Copy);
            return Status;
        }

        VOID
        Remove(
            _In_ const PROPERTYKEY &Key) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            for (auto Item = m_Entries.begin(); Item != m_Entries.end(); Item++)
            {
                if (SameKey(Item->Key, Key))
                {
                    PropVariantClear(&Item->Value);
                    m_Entries.erase(Item);
                    return;
                }
            }
        }

        VOID
        Clear() noexcept
        {
            std::scoped_lock Lock(m_Lock);
            for (Entry &Item : m_Entries)
                PropVariantClear(&Item.Value);
            m_Entries.clear();
        }

        bool
        Has(
            _In_ const PROPERTYKEY &Key) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            const Entry *Found = Find(Key);
            return Found && Found->Value.vt != VT_EMPTY;
        }

        /* The keys that hold a value */
        HRESULT
        Keys(
            _Out_ std::vector<PROPERTYKEY> *Result) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            try
            {
                Result->clear();
                for (const Entry &Item : m_Entries)
                {
                    if (Item.Value.vt != VT_EMPTY)
                        Result->push_back(Item.Key);
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* Writes the changes to the item and forgets them once the item has them */
        HRESULT
        Commit() noexcept
        {
            std::vector<Entry> Changes;
            {
                std::scoped_lock Lock(m_Lock);
                try
                {
                    for (const Entry &Item : m_Entries)
                    {
                        if (!Item.Changed)
                            continue;
                        Entry Copy = { Item.Key, {}, true };
                        if (FAILED(PropVariantCopy(&Copy.Value, &Item.Value)))
                            continue;
                        Changes.push_back(Copy);
                    }
                }
                catch (...)
                {
                    for (Entry &Item : Changes)
                        PropVariantClear(&Item.Value);
                    return E_OUTOFMEMORY;
                }
            }
            if (Changes.empty())
                return S_OK;

            rt::ComPtr<IShellItem2> Item;
            rt::ComPtr<IPropertyStore> Store;
            HRESULT Status = SHCreateItemFromParsingName(m_Path.c_str(), nullptr, __uuidof(IShellItem2), Item.PutVoid());
            if (SUCCEEDED(Status))
                Status = Item->GetPropertyStore(GPS_READWRITE, __uuidof(IPropertyStore), Store.PutVoid());
            for (size_t Index = 0; Index < Changes.size() && SUCCEEDED(Status); Index++)
                Status = Store->SetValue(Changes[Index].Key, Changes[Index].Value);
            if (SUCCEEDED(Status))
                Status = Store->Commit();

            if (SUCCEEDED(Status))
            {
                std::scoped_lock Lock(m_Lock);
                for (const Entry &Written : Changes)
                {
                    Entry *Found = Find(Written.Key);
                    if (Found)
                        Found->Changed = false;
                }
            }
            for (Entry &Written : Changes)
                PropVariantClear(&Written.Value);
            return Status;
        }

        const std::wstring &Path() const noexcept { return m_Path; }

    private:
        struct Entry
        {
            PROPERTYKEY Key;
            PROPVARIANT Value;
            bool Changed;
        };

        Entry *
        Find(
            _In_ const PROPERTYKEY &Key) noexcept
        {
            for (Entry &Item : m_Entries)
            {
                if (SameKey(Item.Key, Key))
                    return &Item;
            }
            return nullptr;
        }

        /* Takes ownership of Value on success; the caller holds the lock */
        HRESULT
        Place(
            _In_ const PROPERTYKEY &Key,
            _In_ const PROPVARIANT &Value,
            _In_ bool Changed,
            _Out_opt_ bool *Replaced) noexcept
        {
            Entry *Found = Find(Key);
            if (Replaced)
                *Replaced = Found && Found->Value.vt != VT_EMPTY;
            if (Found)
            {
                PropVariantClear(&Found->Value);
                Found->Value = Value;
                Found->Changed = Found->Changed || Changed;
                return S_OK;
            }
            try
            {
                m_Entries.push_back({ Key, Value, Changed });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        std::mutex m_Lock;
        const std::wstring m_Path;
        std::vector<Entry> m_Entries;
    };

    using Bag = std::shared_ptr<PropertyBag>;

    HRESULT
    MakeBag(
        _In_ const std::wstring &Path,
        _Out_ Bag *Created) noexcept
    {
        try
        {
            *Created = std::make_shared<PropertyBag>(Path);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    /* Map insert: the name resolves to a key, the box to a PROPVARIANT, and the value becomes a change */
    HRESULT
    InsertNamed(
        _In_ PropertyBag *Store,
        _In_ HSTRING Name,
        _In_opt_ IInspectable *Box,
        _Out_ bool *Replaced) noexcept
    {
        PROPERTYKEY Key = {};
        PROPVARIANT Value;

        *Replaced = false;
        HRESULT Status = KeyFromName(Name, &Key);
        if (SUCCEEDED(Status))
        {
            Status = UnboxValue(Box, &Value);
            if (SUCCEEDED(Status))
                Status = Store->Set(Key, Value, Replaced);
            PropVariantClear(&Value);
        }
        return PropertyError(Status, Name);
    }

    /* The bag seen as IMap<String, Object>, keyed by canonical property name */
    class PropertyMap final : public rt::Object<PropertyMap, wfc::IMap<HSTRING, IInspectable *>, wfc::IIterable<Pair *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IMap`2<String, Object>"; }

        explicit PropertyMap(
            _In_ Bag Store) noexcept : m_Store(std::move(Store))
        {
        }

        STDMETHODIMP
        Lookup(
            HSTRING Name,
            IInspectable **Value) override
        {
            PROPERTYKEY Key = {};
            PROPVARIANT Stored;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = KeyFromName(Name, &Key);
            if (SUCCEEDED(Status))
            {
                Status = m_Store->Get(Key, &Stored);
                if (SUCCEEDED(Status))
                    Status = BoxValue(Stored, Value);
                PropVariantClear(&Stored);
            }
            return PropertyError(Status, Name);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            std::vector<PROPERTYKEY> Keys;

            if (!Size)
                return E_POINTER;
            const HRESULT Status = m_Store->Keys(&Keys);
            *Size = static_cast<UINT32>(Keys.size());
            return Status;
        }

        STDMETHODIMP
        HasKey(
            HSTRING Name,
            boolean *Found) override
        {
            PROPERTYKEY Key = {};

            if (!Found)
                return E_POINTER;
            *Found = FALSE;
            const HRESULT Status = KeyFromName(Name, &Key);
            if (FAILED(Status))
                return PropertyError(Status, Name);
            *Found = m_Store->Has(Key) ? TRUE : FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            wfc::IMapView<HSTRING, IInspectable *> **View) override
        {
            if (!View)
                return E_POINTER;
            *View = nullptr;
            try
            {
                rt::ObservableMap<HSTRING, IInspectable *> Copy;
                const HRESULT Status = Fill(&Copy);
                return FAILED(Status) ? Status : Copy.GetView(View);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        Insert(
            HSTRING Name,
            IInspectable *Value,
            boolean *Replaced) override
        {
            bool Existed = false;

            if (!Replaced)
                return E_POINTER;
            const HRESULT Status = InsertNamed(m_Store.get(), Name, Value, &Existed);
            *Replaced = Existed ? TRUE : FALSE;
            return Status;
        }

        STDMETHODIMP
        Remove(
            HSTRING Name) override
        {
            PROPERTYKEY Key = {};
            const HRESULT Status = KeyFromName(Name, &Key);
            if (FAILED(Status))
                return PropertyError(Status, Name);
            m_Store->Remove(Key);
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            m_Store->Clear();
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Pair *> **Iterator) override
        {
            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            try
            {
                rt::ObservableMap<HSTRING, IInspectable *> Copy;
                const HRESULT Status = Fill(&Copy);
                return FAILED(Status) ? Status : Copy.First(Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        /* Copies the named values into a plain map that views and iterators walk */
        HRESULT
        Fill(
            _Inout_ rt::ObservableMap<HSTRING, IInspectable *> *Copy)
        {
            std::vector<PROPERTYKEY> Keys;
            HRESULT Status = m_Store->Keys(&Keys);
            for (size_t Index = 0; Index < Keys.size() && SUCCEEDED(Status); Index++)
            {
                rt::String Name;
                rt::ComPtr<IInspectable> Box;
                PROPVARIANT Stored;
                boolean Replaced = FALSE;

                Status = NameFromKey(Keys[Index], &Name);
                if (FAILED(Status))
                    break;
                Status = m_Store->Get(Keys[Index], &Stored);
                if (SUCCEEDED(Status))
                    Status = BoxValue(Stored, Box.Put());
                PropVariantClear(&Stored);
                if (SUCCEEDED(Status))
                    Status = Copy->Insert(nullptr, Name.Get(), Box.Get(), &Replaced);
            }
            return Status;
        }

        Bag m_Store;
    };

    /* A string list property that writes itself back to the bag whenever it changes */
    class PropertyStrings final : public rt::Object<PropertyStrings, wfc::IVector<HSTRING>, wfc::IIterable<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<String>"; }

        PropertyStrings(
            _In_ Bag Store,
            _In_ const PROPERTYKEY &Key,
            _In_ wfc::IVector<HSTRING> *Items) noexcept : m_Store(std::move(Store)), m_Key(Key), m_Items(Items)
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            HSTRING *Item) override
        {
            return m_Items->GetAt(Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            return m_Items->get_Size(Size);
        }

        STDMETHODIMP
        GetView(
            wfc::IVectorView<HSTRING> **View) override
        {
            return m_Items->GetView(View);
        }

        STDMETHODIMP
        IndexOf(
            HSTRING Value,
            UINT32 *Index,
            boolean *Found) override
        {
            return m_Items->IndexOf(Value, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            HSTRING Value) override
        {
            const HRESULT Status = m_Items->SetAt(Index, Value);
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            HSTRING Value) override
        {
            const HRESULT Status = m_Items->InsertAt(Index, Value);
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            const HRESULT Status = m_Items->RemoveAt(Index);
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        Append(
            HSTRING Value) override
        {
            const HRESULT Status = m_Items->Append(Value);
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            const HRESULT Status = m_Items->RemoveAtEnd();
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        Clear() override
        {
            const HRESULT Status = m_Items->Clear();
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            HSTRING *Items,
            UINT32 *Actual) override
        {
            return m_Items->GetMany(Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            HSTRING *Items) override
        {
            const HRESULT Status = m_Items->ReplaceAll(Count, Items);
            return FAILED(Status) ? Status : Update();
        }

        STDMETHODIMP
        First(
            wfc::IIterator<HSTRING> **Iterator) override
        {
            rt::ComPtr<wfc::IIterable<HSTRING>> Iterable;
            const HRESULT Status = m_Items.As(Iterable);
            return FAILED(Status) ? Status : Iterable->First(Iterator);
        }

    private:
        /* Stores the whole list as the new value of the property */
        HRESULT
        Update() noexcept
        {
            UINT32 Count = 0;
            std::vector<rt::String> Strings;
            std::vector<PCWSTR> Texts;
            PROPVARIANT Value;

            HRESULT Status = m_Items->get_Size(&Count);
            if (FAILED(Status))
                return Status;
            try
            {
                Strings.resize(Count);
                Texts.resize(Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            for (UINT32 Index = 0; Index < Count && SUCCEEDED(Status); Index++)
            {
                Status = m_Items->GetAt(Index, Strings[Index].Put());
                Texts[Index] = WindowsGetStringRawBuffer(Strings[Index].Get(), nullptr);
            }
            if (SUCCEEDED(Status))
                Status = InitPropVariantFromStringVector(Texts.data(), Count, &Value);
            if (FAILED(Status))
                return Status;
            Status = m_Store->Set(m_Key, Value, nullptr);
            PropVariantClear(&Value);
            return Status;
        }

        Bag m_Store;
        const PROPERTYKEY m_Key;
        rt::ComPtr<wfc::IVector<HSTRING>> m_Items;
    };

    /* Reads every name of an iterable of names into keys; a name that does not resolve fails the call */
    HRESULT
    KeysFromNames(
        _In_opt_ wfc::IIterable<HSTRING> *Names,
        _Out_ std::vector<PROPERTYKEY> *Keys,
        _Out_ rt::String *Failed) noexcept
    {
        rt::ComPtr<wfc::IIterator<HSTRING>> Cursor;
        boolean HasCurrent = FALSE;

        Keys->clear();
        if (!Names)
            return S_OK;
        HRESULT Status = Names->First(Cursor.Put());
        if (SUCCEEDED(Status))
            Status = Cursor->get_HasCurrent(&HasCurrent);
        while (SUCCEEDED(Status) && HasCurrent)
        {
            rt::String Name;
            PROPERTYKEY Key = {};

            Status = Cursor->get_Current(Name.Put());
            if (SUCCEEDED(Status))
                Status = KeyFromName(Name.Get(), &Key);
            if (FAILED(Status))
            {
                *Failed = Name;
                break;
            }
            if (std::none_of(Keys->begin(), Keys->end(), [&Key](const PROPERTYKEY &Have) { return SameKey(Have, Key); }))
            {
                try
                {
                    Keys->push_back(Key);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }
            Status = Cursor->MoveNext(&HasCurrent);
        }
        return Status;
    }

    /* A new bag over the item holding the values of Names, handed out as a map */
    HRESULT
    RetrieveInto(
        _In_ const std::wstring &Path,
        _In_opt_ wfc::IIterable<HSTRING> *Names,
        _Outptr_ WsPropertyMapOperation **Operation) noexcept
    {
        std::vector<PROPERTYKEY> Keys;
        rt::String Failed;
        Bag Store;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        HRESULT Status = KeysFromNames(Names, &Keys, &Failed);
        if (FAILED(Status))
            return PropertyError(Status, Failed.Get());
        Status = MakeBag(Path, &Store);
        if (FAILED(Status))
            return Status;

        return WsRunOperation<WsPropertyMapOperation>([Store, Keys = std::move(Keys)](wfc::IMap<HSTRING, IInspectable *> **Result) -> HRESULT {
            const HRESULT Loaded = Store->Load(Keys.data(), static_cast<UINT>(Keys.size()));
            if (FAILED(Loaded))
                return Loaded;
            return rt::MakeAs<wfc::IMap<HSTRING, IInspectable *>>(new (std::nothrow) PropertyMap(Store), Result);
        }, Operation);
    }

    /* Checks one pair the caller wants saved and puts it in the bag */
    HRESULT
    SavePair(
        _In_ PropertyBag *Store,
        _In_ Pair *Item,
        _Out_ rt::String *Name) noexcept
    {
        rt::ComPtr<IPropertyDescription> Description;
        rt::ComPtr<IInspectable> Value;
        PROPDESC_TYPE_FLAGS Flags = PDTF_DEFAULT;
        bool Replaced = false;

        HRESULT Status = Item->get_Key(Name->Put());
        if (FAILED(Status))
            return Status;
        if (rt::HasEmbeddedNull(Name->Get()))
            return WsReportError(E_INVALIDARG, L"propertiesToSave");

        Status = PSGetPropertyDescriptionByName(WindowsGetStringRawBuffer(Name->Get(), nullptr), __uuidof(IPropertyDescription), Description.PutVoid());
        if (SUCCEEDED(Status))
            Status = Description->GetTypeFlags(PDTF_ISINNATE, &Flags);
        if (FAILED(Status))
            return Status;

        /* Values the system computes cannot be saved */
        if (Flags & PDTF_ISINNATE)
            return WsReportError(E_INVALIDARG, WindowsGetStringRawBuffer(Name->Get(), nullptr));

        Status = Item->get_Value(Value.Put());
        if (FAILED(Status))
            return Status;
        return InsertNamed(Store, Name->Get(), Value.Get(), &Replaced);
    }

    HRESULT
    FlushBag(
        _In_ const Bag &Store,
        _Outptr_ wf::IAsyncAction **Action) noexcept
    {
        return WsRunAction([Store]() -> HRESULT { return Store->Commit(); }, Action);
    }

    /* Puts every pair in the bag, stopping at the first bad one, then writes the bag to the item */
    HRESULT
    SaveInto(
        _In_ const Bag &Store,
        _In_opt_ wfc::IIterable<Pair *> *Values,
        _Outptr_ wf::IAsyncAction **Action) noexcept
    {
        rt::ComPtr<wfc::IIterator<Pair *>> Cursor;
        rt::String Name;
        boolean HasCurrent = FALSE;
        HRESULT Status = S_OK;

        if (!Action)
            return E_POINTER;
        *Action = nullptr;
        if (Values)
        {
            Status = Values->First(Cursor.Put());
            if (SUCCEEDED(Status))
                Status = Cursor->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent)
            {
                rt::ComPtr<Pair> Item;
                Status = Cursor->get_Current(Item.Put());
                if (SUCCEEDED(Status))
                    Status = SavePair(Store.get(), Item.Get(), &Name);
                if (SUCCEEDED(Status))
                    Status = Cursor->MoveNext(&HasCurrent);
            }
        }
        if (SUCCEEDED(Status))
            Status = FlushBag(Store, Action);
        return PropertyError(Status, Name.Get());
    }

    /* What every properties object shares: a bag and the extra property methods over it */
    template <class Derived, class Primary>
    class PropertiesObject : public rt::Object<Derived, Primary, wsfp::IStorageItemExtraProperties>
    {
    public:
        explicit PropertiesObject(
            _In_ Bag Store) noexcept : m_Store(std::move(Store))
        {
        }

        STDMETHODIMP
        RetrievePropertiesAsync(
            wfc::IIterable<HSTRING> *Names,
            WsPropertyMapOperation **Operation) override
        {
            return RetrieveInto(m_Store->Path(), Names, Operation);
        }

        STDMETHODIMP
        SavePropertiesAsync(
            wfc::IIterable<Pair *> *Values,
            wf::IAsyncAction **Operation) override
        {
            return SaveInto(m_Store, Values, Operation);
        }

        STDMETHODIMP
        SavePropertiesAsyncOverloadDefault(
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            return FlushBag(m_Store, Operation);
        }

    protected:
        HRESULT
        ReadString(
            _In_ const PROPERTYKEY &Key,
            _Out_ HSTRING *Value) noexcept
        {
            PROPVARIANT Stored;
            std::vector<std::wstring> Strings;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Store->Get(Key, &Stored);
            if (SUCCEEDED(Status))
            {
                try
                {
                    if (Stored.vt == VT_LPWSTR || Stored.vt == VT_BSTR)
                        Status = StringsOf(Stored, &Strings);
                    else if (Stored.vt != VT_EMPTY && Stored.vt != VT_NULL)
                        Strings.emplace_back(PropVariantToStringWithDefault(Stored, L""));
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            PropVariantClear(&Stored);
            if (FAILED(Status) || Strings.empty())
                return Status;
            return rt::MakeString(Strings.front(), Value);
        }

        HRESULT
        ReadUInt32(
            _In_ const PROPERTYKEY &Key,
            _Out_ UINT32 *Value) noexcept
        {
            PROPVARIANT Stored;

            if (!Value)
                return E_POINTER;
            *Value = 0;
            const HRESULT Status = m_Store->Get(Key, &Stored);
            if (SUCCEEDED(Status))
                *Value = PropVariantToUInt32WithDefault(Stored, 0);
            PropVariantClear(&Stored);
            return Status;
        }

        HRESULT
        ReadDateTime(
            _In_ const PROPERTYKEY &Key,
            _Out_ wf::DateTime *Value) noexcept
        {
            PROPVARIANT Stored;

            if (!Value)
                return E_POINTER;
            Value->UniversalTime = 0;
            HRESULT Status = m_Store->Get(Key, &Stored);
            if (SUCCEEDED(Status) && Stored.vt == VT_FILETIME)
                Status = WsFileTimeToDateTime(Stored.filetime, Value);
            PropVariantClear(&Stored);
            return Status;
        }

        HRESULT
        ReadTimeSpan(
            _In_ const PROPERTYKEY &Key,
            _Out_ wf::TimeSpan *Value) noexcept
        {
            PROPVARIANT Stored;
            ULONGLONG Ticks = 0;

            if (!Value)
                return E_POINTER;
            Value->Duration = 0;
            const HRESULT Status = m_Store->Get(Key, &Stored);
            if (SUCCEEDED(Status) && Stored.vt != VT_EMPTY && SUCCEEDED(PropVariantToUInt64(Stored, &Ticks)))
                Value->Duration = static_cast<INT64>(Ticks);
            PropVariantClear(&Stored);
            return Status;
        }

        /* A double as IReference<Double>, or null when the property is empty */
        HRESULT
        ReadDoubleReference(
            _In_ const PROPERTYKEY &Key,
            _Out_ wf::IReference<DOUBLE> **Value) noexcept
        {
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            rt::ComPtr<IInspectable> Box;
            PROPVARIANT Stored;
            DOUBLE Number = 0;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Store->Get(Key, &Stored);
            if (SUCCEEDED(Status) && Stored.vt != VT_EMPTY && Stored.vt != VT_NULL)
            {
                Status = PropVariantToDouble(Stored, &Number);
                if (SUCCEEDED(Status))
                    Status = ValueStatics(Statics.Put());
                if (SUCCEEDED(Status))
                    Status = Statics->CreateDouble(Number, Box.Put());
                if (SUCCEEDED(Status))
                    Status = Box->QueryInterface(__uuidof(wf::IReference<DOUBLE>), reinterpret_cast<void **>(Value));
            }
            PropVariantClear(&Stored);
            return Status;
        }

        /* A live list over a string list property */
        HRESULT
        ReadStrings(
            _In_ const PROPERTYKEY &Key,
            _Out_ wfc::IVector<HSTRING> **Value) noexcept
        {
            rt::ComPtr<wfc::IVector<HSTRING>> Items;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = SnapshotStrings(Key, Items.Put());
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wfc::IVector<HSTRING>>(new (std::nothrow) PropertyStrings(m_Store, Key, Items.Get()), Value);
        }

        HRESULT
        ReadStringView(
            _In_ const PROPERTYKEY &Key,
            _Out_ wfc::IVectorView<HSTRING> **Value) noexcept
        {
            rt::ComPtr<wfc::IVector<HSTRING>> Items;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const HRESULT Status = SnapshotStrings(Key, Items.Put());
            return FAILED(Status) ? Status : Items->GetView(Value);
        }

        HRESULT
        WriteString(
            _In_ const PROPERTYKEY &Key,
            _In_opt_ HSTRING Value) noexcept
        {
            PROPVARIANT Stored;
            HRESULT Status = InitPropVariantFromString(WindowsGetStringRawBuffer(Value, nullptr), &Stored);
            if (SUCCEEDED(Status))
                Status = m_Store->Set(Key, Stored, nullptr);
            PropVariantClear(&Stored);
            return Status;
        }

        HRESULT
        WriteUInt32(
            _In_ const PROPERTYKEY &Key,
            _In_ UINT32 Value) noexcept
        {
            PROPVARIANT Stored;
            PropVariantInit(&Stored);
            Stored.vt = VT_UI4;
            Stored.ulVal = Value;
            return m_Store->Set(Key, Stored, nullptr);
        }

        HRESULT
        WriteDateTime(
            _In_ const PROPERTYKEY &Key,
            _In_ const wf::DateTime &Value) noexcept
        {
            PROPVARIANT Stored;

            if (Value.UniversalTime < 0)
                return E_INVALIDARG;
            PropVariantInit(&Stored);
            Stored.vt = VT_FILETIME;
            Stored.filetime.dwLowDateTime = static_cast<DWORD>(Value.UniversalTime);
            Stored.filetime.dwHighDateTime = static_cast<DWORD>(static_cast<UINT64>(Value.UniversalTime) >> 32);
            return m_Store->Set(Key, Stored, nullptr);
        }

        Bag m_Store;

    private:
        HRESULT
        SnapshotStrings(
            _In_ const PROPERTYKEY &Key,
            _Outptr_ wfc::IVector<HSTRING> **Items) noexcept
        {
            PROPVARIANT Stored;
            std::vector<std::wstring> Strings;

            HRESULT Status = m_Store->Get(Key, &Stored);
            if (SUCCEEDED(Status))
            {
                try
                {
                    Status = StringsOf(Stored, &Strings);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            PropVariantClear(&Stored);
            if (FAILED(Status))
                return Status;
            return WsCreateStringVector(std::move(Strings), Items);
        }
    };

    class DocumentProperties final : public PropertiesObject<DocumentProperties, wsfp::IDocumentProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.DocumentProperties"; }

        using PropertiesObject::PropertiesObject;

        STDMETHODIMP get_Author(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyAuthor, Value); }
        STDMETHODIMP get_Title(HSTRING *Value) override { return ReadString(KeyTitle, Value); }
        STDMETHODIMP put_Title(HSTRING Value) override { return WriteString(KeyTitle, Value); }
        STDMETHODIMP get_Keywords(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyKeywords, Value); }
        STDMETHODIMP get_Comment(HSTRING *Value) override { return ReadString(KeyComment, Value); }
        STDMETHODIMP put_Comment(HSTRING Value) override { return WriteString(KeyComment, Value); }
    };

    class ImageProperties final : public PropertiesObject<ImageProperties, wsfp::IImageProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.ImageProperties"; }

        using PropertiesObject::PropertiesObject;

        STDMETHODIMP get_Rating(UINT32 *Value) override { return ReadUInt32(KeyRating, Value); }
        STDMETHODIMP put_Rating(UINT32 Value) override { return WriteUInt32(KeyRating, Value); }
        STDMETHODIMP get_Keywords(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyKeywords, Value); }
        STDMETHODIMP get_DateTaken(wf::DateTime *Value) override { return ReadDateTime(KeyDateTaken, Value); }
        STDMETHODIMP put_DateTaken(wf::DateTime Value) override { return WriteDateTime(KeyDateTaken, Value); }
        STDMETHODIMP get_Width(UINT32 *Value) override { return ReadUInt32(KeyImageWidth, Value); }
        STDMETHODIMP get_Height(UINT32 *Value) override { return ReadUInt32(KeyImageHeight, Value); }
        STDMETHODIMP get_Title(HSTRING *Value) override { return ReadString(KeyTitle, Value); }
        STDMETHODIMP put_Title(HSTRING Value) override { return WriteString(KeyTitle, Value); }
        STDMETHODIMP get_Latitude(wf::IReference<DOUBLE> **Value) override { return ReadDoubleReference(KeyLatitude, Value); }
        STDMETHODIMP get_Longitude(wf::IReference<DOUBLE> **Value) override { return ReadDoubleReference(KeyLongitude, Value); }
        STDMETHODIMP get_CameraManufacturer(HSTRING *Value) override { return ReadString(KeyCameraMaker, Value); }
        STDMETHODIMP put_CameraManufacturer(HSTRING Value) override { return WriteString(KeyCameraMaker, Value); }
        STDMETHODIMP get_CameraModel(HSTRING *Value) override { return ReadString(KeyCameraModel, Value); }
        STDMETHODIMP put_CameraModel(HSTRING Value) override { return WriteString(KeyCameraModel, Value); }

        STDMETHODIMP
        get_Orientation(
            wsfp::PhotoOrientation *Value) override
        {
            UINT32 Raw = 0;
            if (!Value)
                return E_POINTER;
            const HRESULT Status = ReadUInt32(KeyPhotoOrientation, &Raw);
            *Value = static_cast<wsfp::PhotoOrientation>(Raw);
            return Status;
        }

        STDMETHODIMP get_PeopleNames(wfc::IVectorView<HSTRING> **Value) override { return ReadStringView(KeyPeopleNames, Value); }
    };

    class MusicProperties final : public PropertiesObject<MusicProperties, wsfp::IMusicProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.MusicProperties"; }

        using PropertiesObject::PropertiesObject;

        STDMETHODIMP get_Album(HSTRING *Value) override { return ReadString(KeyAlbumTitle, Value); }
        STDMETHODIMP put_Album(HSTRING Value) override { return WriteString(KeyAlbumTitle, Value); }
        STDMETHODIMP get_Artist(HSTRING *Value) override { return ReadString(KeyDisplayArtist, Value); }

        /* Windows stores a new artist as the album artist */
        STDMETHODIMP put_Artist(HSTRING Value) override { return WriteString(KeyAlbumArtist, Value); }

        STDMETHODIMP get_Genre(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyGenre, Value); }
        STDMETHODIMP get_TrackNumber(UINT32 *Value) override { return ReadUInt32(KeyTrackNumber, Value); }
        STDMETHODIMP put_TrackNumber(UINT32 Value) override { return WriteUInt32(KeyTrackNumber, Value); }
        STDMETHODIMP get_Title(HSTRING *Value) override { return ReadString(KeyTitle, Value); }
        STDMETHODIMP put_Title(HSTRING Value) override { return WriteString(KeyTitle, Value); }
        STDMETHODIMP get_Rating(UINT32 *Value) override { return ReadUInt32(KeyRating, Value); }
        STDMETHODIMP put_Rating(UINT32 Value) override { return WriteUInt32(KeyRating, Value); }
        STDMETHODIMP get_Duration(wf::TimeSpan *Value) override { return ReadTimeSpan(KeyDuration, Value); }
        STDMETHODIMP get_Bitrate(UINT32 *Value) override { return ReadUInt32(KeyAudioBitrate, Value); }
        STDMETHODIMP get_AlbumArtist(HSTRING *Value) override { return ReadString(KeyAlbumArtist, Value); }
        STDMETHODIMP put_AlbumArtist(HSTRING Value) override { return WriteString(KeyAlbumArtist, Value); }
        STDMETHODIMP get_Composers(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyComposer, Value); }
        STDMETHODIMP get_Conductors(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyConductor, Value); }
        STDMETHODIMP get_Subtitle(HSTRING *Value) override { return ReadString(KeySubtitle, Value); }
        STDMETHODIMP put_Subtitle(HSTRING Value) override { return WriteString(KeySubtitle, Value); }
        STDMETHODIMP get_Producers(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyProducer, Value); }
        STDMETHODIMP get_Publisher(HSTRING *Value) override { return ReadString(KeyPublisher, Value); }
        STDMETHODIMP put_Publisher(HSTRING Value) override { return WriteString(KeyPublisher, Value); }
        STDMETHODIMP get_Writers(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyWriter, Value); }
        STDMETHODIMP get_Year(UINT32 *Value) override { return ReadUInt32(KeyYear, Value); }
        STDMETHODIMP put_Year(UINT32 Value) override { return WriteUInt32(KeyYear, Value); }
    };

    class VideoProperties final : public PropertiesObject<VideoProperties, wsfp::IVideoProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.VideoProperties"; }

        using PropertiesObject::PropertiesObject;

        STDMETHODIMP get_Rating(UINT32 *Value) override { return ReadUInt32(KeyRating, Value); }
        STDMETHODIMP put_Rating(UINT32 Value) override { return WriteUInt32(KeyRating, Value); }
        STDMETHODIMP get_Keywords(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyKeywords, Value); }
        STDMETHODIMP get_Width(UINT32 *Value) override { return ReadUInt32(KeyFrameWidth, Value); }
        STDMETHODIMP get_Height(UINT32 *Value) override { return ReadUInt32(KeyFrameHeight, Value); }
        STDMETHODIMP get_Duration(wf::TimeSpan *Value) override { return ReadTimeSpan(KeyDuration, Value); }
        STDMETHODIMP get_Latitude(wf::IReference<DOUBLE> **Value) override { return ReadDoubleReference(KeyLatitude, Value); }
        STDMETHODIMP get_Longitude(wf::IReference<DOUBLE> **Value) override { return ReadDoubleReference(KeyLongitude, Value); }
        STDMETHODIMP get_Title(HSTRING *Value) override { return ReadString(KeyTitle, Value); }
        STDMETHODIMP put_Title(HSTRING Value) override { return WriteString(KeyTitle, Value); }
        STDMETHODIMP get_Subtitle(HSTRING *Value) override { return ReadString(KeySubtitle, Value); }
        STDMETHODIMP put_Subtitle(HSTRING Value) override { return WriteString(KeySubtitle, Value); }
        STDMETHODIMP get_Producers(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyProducer, Value); }
        STDMETHODIMP get_Publisher(HSTRING *Value) override { return ReadString(KeyPublisher, Value); }
        STDMETHODIMP put_Publisher(HSTRING Value) override { return WriteString(KeyPublisher, Value); }
        STDMETHODIMP get_Writers(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyWriter, Value); }
        STDMETHODIMP get_Year(UINT32 *Value) override { return ReadUInt32(KeyYear, Value); }
        STDMETHODIMP put_Year(UINT32 Value) override { return WriteUInt32(KeyYear, Value); }
        STDMETHODIMP get_Bitrate(UINT32 *Value) override { return ReadUInt32(KeyVideoBitrate, Value); }
        STDMETHODIMP get_Directors(wfc::IVector<HSTRING> **Value) override { return ReadStrings(KeyDirector, Value); }

        STDMETHODIMP
        get_Orientation(
            wsfp::VideoOrientation *Value) override
        {
            UINT32 Raw = 0;
            if (!Value)
                return E_POINTER;
            const HRESULT Status = ReadUInt32(KeyVideoOrientation, &Raw);
            *Value = static_cast<wsfp::VideoOrientation>(Raw);
            return Status;
        }
    };

    /* Loads the keys a typed properties object reads, then makes the object over the loaded bag */
    template <class Object, class Interface, class Operation, size_t Count>
    HRESULT
    MakeTypedProperties(
        _In_ const std::wstring &Path,
        _In_ const PROPERTYKEY (&Keys)[Count],
        _Outptr_ Operation **Pending) noexcept
    {
        Bag Store;

        if (!Pending)
            return E_POINTER;
        *Pending = nullptr;
        const HRESULT Status = MakeBag(Path, &Store);
        if (FAILED(Status))
            return Status;

        return WsRunOperation<Operation>([Store, &Keys](Interface **Result) -> HRESULT {
            const HRESULT Loaded = Store->Load(Keys, static_cast<UINT>(Count));
            if (FAILED(Loaded))
                return Loaded;
            return rt::MakeAs<Interface>(new (std::nothrow) Object(Store), Result);
        }, Pending);
    }

    class ContentProperties final : public PropertiesObject<ContentProperties, wsfp::IStorageItemContentProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.StorageItemContentProperties"; }

        using PropertiesObject::PropertiesObject;

        STDMETHODIMP
        GetMusicPropertiesAsync(
            MusicOperation **Operation) override
        {
            return MakeTypedProperties<MusicProperties, wsfp::IMusicProperties>(m_Store->Path(), MusicKeys, Operation);
        }

        STDMETHODIMP
        GetVideoPropertiesAsync(
            VideoOperation **Operation) override
        {
            return MakeTypedProperties<VideoProperties, wsfp::IVideoProperties>(m_Store->Path(), VideoKeys, Operation);
        }

        STDMETHODIMP
        GetImagePropertiesAsync(
            ImageOperation **Operation) override
        {
            return MakeTypedProperties<ImageProperties, wsfp::IImageProperties>(m_Store->Path(), ImageKeys, Operation);
        }

        STDMETHODIMP
        GetDocumentPropertiesAsync(
            DocumentOperation **Operation) override
        {
            return MakeTypedProperties<DocumentProperties, wsfp::IDocumentProperties>(m_Store->Path(), DocumentKeys, Operation);
        }
    };
}

HRESULT
WsCreateContentProperties(
    _In_ const std::wstring &Path,
    _Outptr_ wsfp::IStorageItemContentProperties **Properties) noexcept
{
    Bag Store;

    if (!Properties)
        return E_POINTER;
    *Properties = nullptr;
    const HRESULT Status = MakeBag(Path, &Store);
    if (FAILED(Status))
        return Status;
    return rt::MakeAs<wsfp::IStorageItemContentProperties>(new (std::nothrow) ContentProperties(std::move(Store)), Properties);
}

HRESULT
WsRetrievePropertiesAsync(
    _In_ const std::wstring &Path,
    _In_opt_ wfc::IIterable<HSTRING> *Names,
    _Outptr_ WsPropertyMapOperation **Operation) noexcept
{
    return RetrieveInto(Path, Names, Operation);
}

HRESULT
WsSavePropertiesAsync(
    _In_ const std::wstring &Path,
    _In_opt_ wfc::IIterable<wfc::IKeyValuePair<HSTRING, IInspectable *> *> *Values,
    _Outptr_ wf::IAsyncAction **Operation) noexcept
{
    Bag Store;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    const HRESULT Status = MakeBag(Path, &Store);
    if (FAILED(Status))
        return Status;
    return SaveInto(Store, Values, Operation);
}

HRESULT
WsIsPropertySupportedForPartialFileAsync(
    _In_ std::wstring_view ProviderId,
    _In_ HSTRING Name,
    _Outptr_ IInspectable **Operation) noexcept
{
    rt::String Property;
    std::wstring Provider;
    WsFlushOperation *Pending = nullptr;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    HRESULT Status = Property.Duplicate(Name);
    if (FAILED(Status))
        return Status;
    try
    {
        Provider = ProviderId;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    Status = WsRunOperation<WsFlushOperation>([Property, Provider = std::move(Provider)](boolean *Result) -> HRESULT {
        rt::ComPtr<IWsSyncRootManager> Manager;
        rt::ComPtr<IWsProviderPropertyCapabilities> Capabilities;
        boolean Supported = FALSE;

        HRESULT Outcome = CoCreateInstance(CLSID_WsSyncRootManager, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWsSyncRootManager), Manager.PutVoid());
        if (SUCCEEDED(Outcome))
            Outcome = Manager->GetProviderCapabilities(Provider.c_str(), __uuidof(IWsProviderPropertyCapabilities), Capabilities.PutVoid());
        if (SUCCEEDED(Outcome))
            Outcome = Capabilities->IsPropertySupported(Property.Get(), &Supported);
        if (SUCCEEDED(Outcome))
            *Result = Supported;
        return Outcome;
    }, &Pending);
    if (FAILED(Status))
        return Status;
    *Operation = Pending;
    return S_OK;
}
