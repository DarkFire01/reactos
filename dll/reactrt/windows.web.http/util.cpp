/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared helpers of windows.web.http.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

HRESULT
HttpOriginate(
    _In_ HRESULT Status,
    _In_opt_ PCWSTR Parameter)
{
    rt::String Message;

    if (Parameter)
        Message.Set(Parameter);
    RoOriginateError(Status, Message.Get());
    return Status;
}

bool
HttpIsToken(
    _In_ std::wstring_view Text)
{
    static constexpr std::wstring_view Separators = L"\"(),/:;<=>?@[\\]{}";

    if (Text.empty())
        return false;
    for (wchar_t Character : Text)
    {
        if (Character < 33 || Character > 126)
            return false;
        if (Separators.find(Character) != std::wstring_view::npos)
            return false;
    }
    return true;
}

bool
HttpIsValueText(
    _In_ std::wstring_view Text)
{
    for (wchar_t Character : Text)
    {
        if ((Character < 0x20 && Character != L'\t') || Character == 0x7F)
            return false;
    }
    return true;
}

bool
HttpEqualsNoCase(
    _In_ std::wstring_view Left,
    _In_ std::wstring_view Right)
{
    if (Left.size() != Right.size())
        return false;
    if (Left.empty())
        return true;
    return CompareStringOrdinal(Left.data(), static_cast<int>(Left.size()), Right.data(), static_cast<int>(Right.size()), TRUE) == CSTR_EQUAL;
}

std::wstring_view
HttpTrim(
    _In_ std::wstring_view Text)
{
    while (!Text.empty() && (Text.front() == L' ' || Text.front() == L'\t'))
        Text.remove_prefix(1);
    while (!Text.empty() && (Text.back() == L' ' || Text.back() == L'\t'))
        Text.remove_suffix(1);
    return Text;
}

template <class Factory>
static HRESULT
HttpGetFactory(
    _In_ PCWSTR ClassName,
    _Out_ rt::ComPtr<Factory> &Out)
{
    const rt::StringReference Name(ClassName);
    return RoGetActivationFactory(Name.Get(), __uuidof(Factory), Out.PutVoid());
}

HRESULT
HttpCreateBuffer(
    _In_ UINT32 Capacity,
    _COM_Outptr_ wss::IBuffer **Buffer)
{
    rt::ComPtr<wss::IBufferFactory> Factory;

    *Buffer = nullptr;
    HRESULT Status = HttpGetFactory(L"Windows.Storage.Streams.Buffer", Factory);
    if (FAILED(Status))
        return Status;
    return Factory->Create(Capacity, Buffer);
}

HRESULT
HttpBufferBytes(
    _In_ wss::IBuffer *Buffer,
    _Outptr_ BYTE **Bytes)
{
    rt::ComPtr<IBufferByteAccess> Access;

    *Bytes = nullptr;
    HRESULT Status = Buffer->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
    if (FAILED(Status))
        return Status;
    return Access->Buffer(Bytes);
}

HRESULT
HttpCopyToBuffer(
    _In_reads_bytes_(Length) const BYTE *Data,
    _In_ UINT32 Length,
    _COM_Outptr_ wss::IBuffer **Buffer)
{
    rt::ComPtr<wss::IBuffer> Created;
    BYTE *Bytes;

    *Buffer = nullptr;
    HRESULT Status = HttpCreateBuffer(Length, Created.Put());
    if (FAILED(Status))
        return Status;
    Status = HttpBufferBytes(Created.Get(), &Bytes);
    if (FAILED(Status))
        return Status;
    if (Length)
        CopyMemory(Bytes, Data, Length);
    Status = Created->put_Length(Length);
    if (FAILED(Status))
        return Status;
    *Buffer = Created.Detach();
    return S_OK;
}

/* Boxes a value through Windows.Foundation.PropertyValue and asks the box for its IReference */
template <class T, class Maker>
static HRESULT
HttpBox(
    _In_ Maker Make,
    _COM_Outptr_ wf::IReference<T> **Box)
{
    rt::ComPtr<wf::IPropertyValueStatics> Statics;
    rt::ComPtr<IInspectable> Value;

    *Box = nullptr;
    HRESULT Status = HttpGetFactory(L"Windows.Foundation.PropertyValue", Statics);
    if (FAILED(Status))
        return Status;
    Status = Make(Statics.Get(), Value.Put());
    if (FAILED(Status))
        return Status;
    return Value->QueryInterface(__uuidof(wf::IReference<T>), reinterpret_cast<void **>(Box));
}

HRESULT
HttpBoxUInt64(
    _In_ UINT64 Value,
    _COM_Outptr_ wf::IReference<UINT64> **Box)
{
    return HttpBox<UINT64>([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateUInt64(Value, Out); }, Box);
}

HRESULT
HttpBoxUInt32(
    _In_ UINT32 Value,
    _COM_Outptr_ wf::IReference<UINT32> **Box)
{
    return HttpBox<UINT32>([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateUInt32(Value, Out); }, Box);
}

HRESULT
HttpBoxDateTime(
    _In_ wf::DateTime Value,
    _COM_Outptr_ wf::IReference<wf::DateTime> **Box)
{
    return HttpBox<wf::DateTime>([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateDateTime(Value, Out); }, Box);
}

HRESULT
HttpBoxTimeSpan(
    _In_ wf::TimeSpan Value,
    _COM_Outptr_ wf::IReference<wf::TimeSpan> **Box)
{
    return HttpBox<wf::TimeSpan>([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateTimeSpan(Value, Out); }, Box);
}

HRESULT
HttpCreateUri(
    _In_ std::wstring_view Text,
    _COM_Outptr_ wf::IUriRuntimeClass **Uri)
{
    rt::ComPtr<wf::IUriRuntimeClassFactory> Factory;
    rt::String Value;

    *Uri = nullptr;
    HRESULT Status = HttpGetFactory(L"Windows.Foundation.Uri", Factory);
    if (FAILED(Status))
        return Status;
    Status = Value.Set(Text);
    if (FAILED(Status))
        return Status;
    return Factory->CreateUri(Value.Get(), Uri);
}

HRESULT
HttpUriText(
    _In_ wf::IUriRuntimeClass *Uri,
    _Out_ std::wstring &Text)
{
    rt::String Value;

    Text.clear();
    HRESULT Status = Uri->get_AbsoluteUri(Value.Put());
    if (FAILED(Status))
        return Status;
    Text.assign(Value.View());
    return S_OK;
}

std::wstring
HttpClassName(
    _In_opt_ IUnknown *Object)
{
    rt::ComPtr<IInspectable> Inspectable;
    rt::String Name;

    if (!Object || FAILED(Object->QueryInterface(__uuidof(IInspectable), Inspectable.PutVoid())))
        return std::wstring();
    if (FAILED(Inspectable->GetRuntimeClassName(Name.Put())))
        return std::wstring();
    return std::wstring(Name.View());
}

HRESULT
HttpObjectText(
    _In_opt_ IUnknown *Object,
    _Out_ std::wstring &Text)
{
    rt::ComPtr<wf::IStringable> Stringable;
    rt::String Value;

    Text.clear();
    if (!Object)
        return S_OK;
    HRESULT Status = Object->QueryInterface(__uuidof(wf::IStringable), Stringable.PutVoid());
    if (FAILED(Status))
        return Status;
    Status = Stringable->ToString(Value.Put());
    if (FAILED(Status))
        return Status;
    Text.assign(Value.View());
    return S_OK;
}

bool
HttpParseDate(
    _In_ std::wstring_view Text,
    _Out_ wf::DateTime *Value)
{
    SYSTEMTIME Time;
    FILETIME FileTime;

    Value->UniversalTime = 0;
    Text = HttpTrim(Text);
    if (Text.empty())
        return false;

    const std::wstring Copy(Text);
    if (!WinHttpTimeToSystemTime(Copy.c_str(), &Time) || !SystemTimeToFileTime(&Time, &FileTime))
        return false;
    Value->UniversalTime = static_cast<INT64>((static_cast<UINT64>(FileTime.dwHighDateTime) << 32) | FileTime.dwLowDateTime);
    return true;
}

std::wstring
HttpFormatDate(
    _In_ wf::DateTime Value)
{
    WCHAR Text[WINHTTP_TIME_FORMAT_BUFSIZE / sizeof(WCHAR)];
    SYSTEMTIME Time;
    FILETIME FileTime;

    FileTime.dwLowDateTime = static_cast<DWORD>(Value.UniversalTime);
    FileTime.dwHighDateTime = static_cast<DWORD>(static_cast<UINT64>(Value.UniversalTime) >> 32);
    if (!FileTimeToSystemTime(&FileTime, &Time) || !WinHttpTimeFromSystemTime(&Time, Text))
        return std::wstring();
    return std::wstring(Text);
}

bool
HttpParseNumber(
    _In_ std::wstring_view Text,
    _In_ UINT64 Limit,
    _Out_ UINT64 *Value)
{
    UINT64 Result = 0;

    *Value = 0;
    Text = HttpTrim(Text);
    if (Text.empty())
        return false;
    for (wchar_t Character : Text)
    {
        if (Character < L'0' || Character > L'9')
            return false;
        const UINT64 Digit = Character - L'0';
        if (Result > (Limit - Digit) / 10)
            return false;
        Result = Result * 10 + Digit;
    }
    *Value = Result;
    return true;
}

static int
HttpBase64Digit(
    _In_ wchar_t Character)
{
    if (Character >= L'A' && Character <= L'Z')
        return Character - L'A';
    if (Character >= L'a' && Character <= L'z')
        return Character - L'a' + 26;
    if (Character >= L'0' && Character <= L'9')
        return Character - L'0' + 52;
    if (Character == L'+')
        return 62;
    if (Character == L'/')
        return 63;
    return -1;
}

bool
HttpDecodeBase64(
    _In_ std::wstring_view Text,
    _Out_ std::vector<BYTE> &Bytes)
{
    UINT32 Accumulator = 0;
    int Bits = 0;
    size_t Padding = 0;

    Bytes.clear();
    Text = HttpTrim(Text);
    if (Text.empty() || Text.size() % 4)
        return false;
    for (size_t Index = 0; Index < Text.size(); Index++)
    {
        if (Text[Index] == L'=')
        {
            if (Index < Text.size() - 2)
                return false;
            Padding++;
            continue;
        }
        if (Padding)
            return false;
        const int Digit = HttpBase64Digit(Text[Index]);
        if (Digit < 0)
            return false;
        Accumulator = (Accumulator << 6) | static_cast<UINT32>(Digit);
        Bits += 6;
        if (Bits >= 8)
        {
            Bits -= 8;
            Bytes.push_back(static_cast<BYTE>(Accumulator >> Bits));
        }
    }
    return true;
}

std::wstring
HttpEncodeBase64(
    _In_reads_bytes_(Length) const BYTE *Data,
    _In_ UINT32 Length)
{
    static constexpr wchar_t Digits[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::wstring Text;

    for (UINT32 Index = 0; Index < Length; Index += 3)
    {
        const UINT32 Left = Length - Index;
        UINT32 Group = static_cast<UINT32>(Data[Index]) << 16;
        if (Left > 1)
            Group |= static_cast<UINT32>(Data[Index + 1]) << 8;
        if (Left > 2)
            Group |= Data[Index + 2];
        Text.push_back(Digits[(Group >> 18) & 63]);
        Text.push_back(Digits[(Group >> 12) & 63]);
        Text.push_back(Left > 1 ? Digits[(Group >> 6) & 63] : L'=');
        Text.push_back(Left > 2 ? Digits[Group & 63] : L'=');
    }
    return Text;
}

static VOID
CALLBACK
HttpRunWork(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _In_ PVOID Context)
{
    std::unique_ptr<std::function<void()>> Work(static_cast<std::function<void()> *>(Context));
    UNREFERENCED_PARAMETER(Instance);

    const HRESULT Status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    (*Work)();
    Work.reset();
    if (SUCCEEDED(Status))
        CoUninitialize();
}

HRESULT
HttpQueueWork(
    _In_ std::function<void()> Work)
{
    std::function<void()> *Queued = new (std::nothrow) std::function<void()>(std::move(Work));

    if (!Queued)
        return E_OUTOFMEMORY;
    if (!TrySubmitThreadpoolCallback(HttpRunWork, Queued, nullptr))
    {
        const DWORD Error = GetLastError();
        delete Queued;
        return HRESULT_FROM_WIN32(Error);
    }
    return S_OK;
}
