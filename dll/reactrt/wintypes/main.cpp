/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of wintypes.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

namespace
{
    const rt::ClassEntry WtClasses[] = {
        { L"Windows.Foundation.PropertyValue", WtCreatePropertyValueFactory },
        { L"Windows.Foundation.Collections.PropertySet", WtCreatePropertySetFactory },
        { L"Windows.Foundation.Collections.ValueSet", WtCreateValueSetFactory },
        { L"Windows.Foundation.Collections.StringMap", WtCreateStringMapFactory },
        { L"Windows.Foundation.Metadata.ApiInformation", WtCreateApiInformationFactory },
        { L"Windows.Foundation.Deferral", WtCreateDeferralFactory },
        { L"Windows.Foundation.GuidHelper", WtCreateGuidHelperFactory, true },
        { L"Windows.Foundation.MemoryBuffer", WtCreateMemoryBufferFactory },
        { L"Windows.Storage.Streams.Buffer", WtCreateBufferFactory },
        { L"Windows.Storage.Streams.DataReader", WtCreateDataReaderFactory },
        { L"Windows.Storage.Streams.DataWriter", WtCreateDataWriterFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(WtClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}

/* The only classic COM class is the unmarshaler of buffers that left their process */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    if (IsEqualCLSID(Clsid, CLSID_WtBufferProxy))
        return WtBufferProxyClassFactory()->QueryInterface(Iid, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}
