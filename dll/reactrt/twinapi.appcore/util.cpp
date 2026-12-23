/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boxed values, PropertySets and deferrals
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

const CLSID CLSID_AcServiceBrokerLocator = { 0x3480a401, 0xbde9, 0x4407, { 0xbc, 0x02, 0x79, 0x8a, 0x86, 0x6a, 0xc0, 0x51 } };
const GUID IID_AcTileActivatedInfo = { 0x80e4a3b1, 0x3980, 0x4f17, { 0xb7, 0x38, 0x89, 0x19, 0x4e, 0x0b, 0x8f, 0x65 } };
const GUID IID_AcActivationViewSwitcher = { 0xdca71bb6, 0x7350, 0x492b, { 0xaa, 0xc7, 0xc8, 0xa1, 0x3d, 0x72, 0x24, 0xad } };

/* Exported by kernel32; the ReactOS SDK headers do not declare it yet */
extern "C"
DECLSPEC_IMPORT
VOID
WINAPI
RaiseFailFastException(
    _In_opt_ PEXCEPTION_RECORD ExceptionRecord,
    _In_opt_ PCONTEXT ContextRecord,
    _In_ DWORD Flags);

void
AcFailFast(
    _In_ HRESULT Status) noexcept
{
    RaiseFailFastException(nullptr, nullptr, 0);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(Status));
    for (;;)
        Sleep(INFINITE);
}

HRESULT
AcCreatePropertySet(
    _Outptr_ wfc::IPropertySet **Set) noexcept
{
    rt::ComPtr<IInspectable> Instance;
    const rt::StringReference Name(L"Windows.Foundation.Collections.PropertySet");

    *Set = nullptr;
    const HRESULT Status = RoActivateInstance(Name.Get(), Instance.Put());
    if (FAILED(Status))
        return Status;
    return Instance->QueryInterface(__uuidof(wfc::IPropertySet), reinterpret_cast<void **>(Set));
}

namespace
{
    HRESULT
    ValueStatics(
        _Outptr_ wf::IPropertyValueStatics **Statics) noexcept
    {
        const rt::StringReference Name(L"Windows.Foundation.PropertyValue");
        return RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), reinterpret_cast<void **>(Statics));
    }

    /* Creates a box through one of the PropertyValue statics Create methods */
    template <class Make>
    HRESULT
    Box(
        _In_ Make &&Create,
        _Outptr_ IInspectable **Out) noexcept
    {
        rt::ComPtr<wf::IPropertyValueStatics> Statics;

        *Out = nullptr;
        const HRESULT Status = ValueStatics(Statics.Put());
        if (FAILED(Status))
            return Status;
        return Create(Statics.Get(), Out);
    }
}

HRESULT
AcBoxUInt32(
    _In_ UINT32 Value,
    _Outptr_ IInspectable **Box) noexcept
{
    return ::Box([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateUInt32(Value, Out); }, Box);
}

HRESULT
AcBoxInt32(
    _In_ INT32 Value,
    _Outptr_ IInspectable **Box) noexcept
{
    return ::Box([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateInt32(Value, Out); }, Box);
}

HRESULT
AcBoxUInt64(
    _In_ UINT64 Value,
    _Outptr_ IInspectable **Box) noexcept
{
    return ::Box([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateUInt64(Value, Out); }, Box);
}

HRESULT
AcBoxBoolean(
    _In_ boolean Value,
    _Outptr_ IInspectable **Box) noexcept
{
    return ::Box([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateBoolean(Value, Out); }, Box);
}

HRESULT
AcBoxString(
    _In_opt_ HSTRING Value,
    _Outptr_ IInspectable **Box) noexcept
{
    return ::Box([Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateString(Value, Out); }, Box);
}

HRESULT
AcBoxGuid(
    _In_ const GUID &Value,
    _Outptr_ IInspectable **Box) noexcept
{
    return ::Box([&Value](wf::IPropertyValueStatics *Statics, IInspectable **Out) { return Statics->CreateGuid(Value, Out); }, Box);
}

HRESULT
AcCreateDeferral(
    _In_ std::function<void()> Completed,
    _Outptr_ wf::IDeferral **Deferral) noexcept
{
    rt::ComPtr<wf::IDeferralFactory> Factory;
    const rt::StringReference Name(L"Windows.Foundation.Deferral");

    *Deferral = nullptr;
    HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IDeferralFactory), Factory.PutVoid());
    if (FAILED(Status))
        return Status;

    rt::ComPtr<wf::IDeferralCompletedHandler> Handler = rt::MakeDelegate<wf::IDeferralCompletedHandler>([Completed = std::move(Completed)]() {
        if (Completed)
            Completed();
        return S_OK;
    });
    if (!Handler)
        return E_OUTOFMEMORY;
    return Factory->Create(Handler.Get(), Deferral);
}
