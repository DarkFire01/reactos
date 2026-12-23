/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Activation entry points of windows.web.http.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

namespace
{
    const rt::ClassEntry HttpClasses[] = {
        { L"Windows.Web.Http.Filters.HttpBaseProtocolFilter", HttpCreateFilterFactory },
        { L"Windows.Web.Http.Headers.HttpContentHeaderCollection", HttpCreateContentHeadersFactory },
        { L"Windows.Web.Http.Headers.HttpCredentialsHeaderValue", HttpCreateCredentialsFactory },
        { L"Windows.Web.Http.Headers.HttpMediaTypeHeaderValue", HttpCreateMediaTypeFactory },
        { L"Windows.Web.Http.Headers.HttpNameValueHeaderValue", HttpCreateNameValueFactory },
        { L"Windows.Web.Http.HttpBufferContent", HttpCreateBufferContentFactory },
        { L"Windows.Web.Http.HttpClient", HttpCreateClientFactory },
        { L"Windows.Web.Http.HttpMethod", HttpCreateMethodFactory },
        { L"Windows.Web.Http.HttpRequestMessage", HttpCreateRequestFactory },
        { L"Windows.Web.Http.HttpResponseMessage", HttpCreateResponseFactory },
        { L"Windows.Web.Http.HttpStreamContent", HttpCreateStreamContentFactory },
        { L"Windows.Web.Http.HttpStringContent", HttpCreateStringContentFactory },
    };
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(HttpClasses, ClassId, Factory);
}

/* The module has no classic COM classes */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Iid);

    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
