/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows.Web.Http.HttpMethod
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

namespace
{
    class HttpMethodObject final : public rt::Object<HttpMethodObject, wwh::IHttpMethod, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpMethod"; }

        HRESULT
        Initialize(
            _In_ HSTRING Method)
        {
            return m_Method.Duplicate(Method);
        }

        STDMETHODIMP
        get_Method(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return m_Method.CopyTo(Value);
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Method.CopyTo(Value);
        }

    private:
        rt::String m_Method;
    };

    HRESULT
    CreateMethod(
        _In_ HSTRING Method,
        _COM_Outptr_ wwh::IHttpMethod **Value)
    {
        *Value = nullptr;
        if (WindowsIsStringEmpty(Method) || !HttpIsToken(rt::View(Method)))
            return HttpOriginate(E_INVALIDARG, L"methodString");

        rt::ComPtr<HttpMethodObject> Created = rt::Make<HttpMethodObject>();
        if (!Created)
            return E_OUTOFMEMORY;
        HRESULT Status = Created->Initialize(Method);
        if (FAILED(Status))
            return Status;
        *Value = Created.Detach();
        return S_OK;
    }

    /* The well known methods are made once and shared, as the statics hand out the same object each time */
    constexpr PCWSTR KnownMethods[] = { L"DELETE", L"GET", L"HEAD", L"OPTIONS", L"PATCH", L"POST", L"PUT" };

    std::mutex KnownLock;
    rt::ComPtr<wwh::IHttpMethod> KnownObjects[ARRAYSIZE(KnownMethods)];

    HRESULT
    GetKnownMethod(
        _In_ size_t Index,
        _COM_Outptr_ wwh::IHttpMethod **Method)
    {
        *Method = nullptr;
        std::scoped_lock Lock(KnownLock);
        if (!KnownObjects[Index])
        {
            const rt::StringReference Name(KnownMethods[Index]);
            HRESULT Status = CreateMethod(Name.Get(), KnownObjects[Index].Put());
            if (FAILED(Status))
                return Status;
        }
        return KnownObjects[Index].CopyTo(Method);
    }

    class HttpMethodFactory final
        : public rt::ActivationFactory<HttpMethodFactory, wwh::IHttpMethodFactory, wwh::IHttpMethodStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpMethod"; }

        STDMETHODIMP
        Create(
            _In_ HSTRING Method,
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            if (!Value)
                return E_POINTER;
            return CreateMethod(Method, Value);
        }

        STDMETHODIMP
        get_Delete(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(0, Value);
        }

        STDMETHODIMP
        get_Get(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(1, Value);
        }

        STDMETHODIMP
        get_Head(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(2, Value);
        }

        STDMETHODIMP
        get_Options(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(3, Value);
        }

        STDMETHODIMP
        get_Patch(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(4, Value);
        }

        STDMETHODIMP
        get_Post(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(5, Value);
        }

        STDMETHODIMP
        get_Put(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            return Known(6, Value);
        }

    private:
        static HRESULT
        Known(
            _In_ size_t Index,
            _COM_Outptr_ wwh::IHttpMethod **Value)
        {
            if (!Value)
                return E_POINTER;
            return GetKnownMethod(Index, Value);
        }
    };
}

HRESULT
HttpStandardMethod(
    _In_ PCWSTR Name,
    _COM_Outptr_ wwh::IHttpMethod **Method)
{
    for (size_t Index = 0; Index < ARRAYSIZE(KnownMethods); Index++)
    {
        if (!wcscmp(KnownMethods[Index], Name))
            return GetKnownMethod(Index, Method);
    }
    *Method = nullptr;
    return E_INVALIDARG;
}

HRESULT
HttpCreateMethodFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<HttpMethodFactory>(Factory);
}
