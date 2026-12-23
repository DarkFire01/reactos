/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Boxed values and error reporting shared by the runtime classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"

namespace
{
    template <class Fill, class Reference>
    HRESULT
    BoxWith(
        _In_ Fill &&Create,
        _COM_Outptr_ Reference **Box) noexcept
    {
        rt::ComPtr<wf::IPropertyValueStatics> Values;
        rt::ComPtr<IInspectable> Made;
        HRESULT Status;

        if (!Box)
            return E_POINTER;
        *Box = nullptr;

        Status = RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.PropertyValue").Get(),
                                        __uuidof(wf::IPropertyValueStatics),
                                        Values.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Create(Values.Get(), Made.Put());
        if (FAILED(Status))
            return Status;
        return Made->QueryInterface(__uuidof(Reference), reinterpret_cast<void **>(Box));
    }
}

HRESULT
NcBoxUInt8(
    _In_ BYTE Value,
    _COM_Outptr_ wf::IReference<BYTE> **Box) noexcept
{
    return BoxWith([Value](wf::IPropertyValueStatics *Values, IInspectable **Out) { return Values->CreateUInt8(Value, Out); }, Box);
}

HRESULT
NcBoxGuid(
    _In_ REFGUID Value,
    _COM_Outptr_ wf::IReference<GUID> **Box) noexcept
{
    const GUID Copy = Value;
    return BoxWith([Copy](wf::IPropertyValueStatics *Values, IInspectable **Out) { return Values->CreateGuid(Copy, Out); }, Box);
}

HRESULT
NcBoxBoolean(
    _In_ bool Value,
    _COM_Outptr_ wf::IReference<bool> **Box) noexcept
{
    return BoxWith([Value](wf::IPropertyValueStatics *Values, IInspectable **Out) { return Values->CreateBoolean(Value, Out); }, Box);
}

/* Records which argument was missing, the way the platform reports a null out pointer */
HRESULT
NcReportNull(
    _In_ PCWSTR Name,
    _In_ HRESULT Status) noexcept
{
    RoOriginateError(Status, rt::StringReference(Name).Get());
    return Status;
}
