/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Request and response messages and transport information
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

using PropertyPair = wfc::IKeyValuePair<HSTRING, IInspectable *>;
using PropertyMapInterface = wfc::IMap<HSTRING, IInspectable *>;

template <>
struct rt::InterfaceName<PropertyPair>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IKeyValuePair`2<String, Object>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<PropertyPair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>";
};

template <>
struct rt::InterfaceName<wfc::IIterable<PropertyPair *>>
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

/* Private way to mark one of our requests as sent */
struct __declspec(uuid("a1d5c3f2-6b0e-4f7a-9e21-3c8d5b7a4e90")) __declspec(novtable) IRequestSendState : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Claim() = 0;
};

namespace
{
    /* The Properties map of a request: an agile string to object map */
    class PropertyMap final : public rt::Object<PropertyMap, PropertyMapInterface, wfc::IIterable<PropertyPair *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IMap`2<String, Object>"; }

        STDMETHODIMP
        Lookup(
            _In_ HSTRING Key,
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            return m_Map.Lookup(Key, Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            return m_Map.Size(Size);
        }

        STDMETHODIMP
        HasKey(
            _In_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            return m_Map.HasKey(Key, Found);
        }

        STDMETHODIMP
        GetView(
            _COM_Outptr_ wfc::IMapView<HSTRING, IInspectable *> **View) override
        {
            return m_Map.GetView(View);
        }

        STDMETHODIMP
        Insert(
            _In_ HSTRING Key,
            _In_opt_ IInspectable *Value,
            _Out_ boolean *Replaced) override
        {
            return m_Map.Insert(nullptr, Key, Value, Replaced);
        }

        STDMETHODIMP
        Remove(
            _In_ HSTRING Key) override
        {
            return m_Map.Remove(nullptr, Key);
        }

        STDMETHODIMP
        Clear() override
        {
            return m_Map.Clear(nullptr);
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<PropertyPair *> **Iterator) override
        {
            return m_Map.First(Iterator);
        }

    private:
        rt::ObservableMap<HSTRING, IInspectable *> m_Map;
    };

    /* Certificate details stay empty: requests never report what the server presented */
    class TransportInformation final : public rt::Object<TransportInformation, wwh::IHttpTransportInformation, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpTransportInformation"; }

        STDMETHODIMP
        get_ServerCertificate(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_ServerCertificateErrorSeverity(
            _Out_ INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        get_ServerCertificateErrors(
            _COM_Outptr_ wfc::IVectorView<wscc::ChainValidationResult> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            auto Empty = std::make_shared<const std::vector<wscc::ChainValidationResult>>();
            return rt::MakeAs<wfc::IVectorView<wscc::ChainValidationResult>>(
                new (std::nothrow) HttpVectorView<wscc::ChainValidationResult>(std::move(Empty)), Value);
        }

        STDMETHODIMP
        get_ServerIntermediateCertificates(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(L"ServerCertificate: '<null>', ServerCertificateErrorSeverity: None, ServerCertificateErrors:\r\n{\r\n}, "
                                  L"ServerIntermediateCertificates:\r\n{\r\n}",
                                  Value);
        }
    };

    /* Appends the content's header block, or <null> when there is no content */
    void
    AppendContentHeaders(
        _In_opt_ wwh::IHttpContent *Content,
        _Inout_ std::wstring &Text)
    {
        rt::ComPtr<wwhh::IHttpContentHeaderCollection> Headers;
        std::wstring Block;

        if (Content && SUCCEEDED(Content->get_Headers(Headers.Put())) && Headers && SUCCEEDED(HttpObjectText(Headers.Get(), Block)))
            Text.append(Block);
        else
            Text.append(L"<null>");
    }

    class RequestMessage final
        : public rt::Object<RequestMessage, wwh::IHttpRequestMessage, wwh::IHttpRequestMessage2, wf::IClosable, wf::IStringable,
                            rt::Cloaked<IRequestSendState>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpRequestMessage"; }

        HRESULT
        Initialize(
            _In_ wwh::IHttpMethod *Method)
        {
            rt::ComPtr<IInspectable> Collection;

            HRESULT Status = put_Method(Method);
            if (SUCCEEDED(Status))
                Status = HttpCreateHeaderCollection(HeaderOwner::Request, Collection.Put());
            if (SUCCEEDED(Status))
                Status = Collection->QueryInterface(__uuidof(wwhh::IHttpRequestHeaderCollection), m_Headers.PutVoid());
            if (FAILED(Status))
                return Status;
            m_Properties = rt::Make<PropertyMap>();
            m_Transport = rt::Make<TransportInformation>();
            if (!m_Properties || !m_Transport)
                return E_OUTOFMEMORY;
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE
        Claim() override
        {
            if (m_Sent.exchange(true))
                return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);
            return S_OK;
        }

        STDMETHODIMP
        get_Content(
            _COM_Outptr_result_maybenull_ wwh::IHttpContent **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Content.CopyTo(Value);
        }

        STDMETHODIMP
        put_Content(
            _In_opt_ wwh::IHttpContent *Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_Content = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Headers(
            _COM_Outptr_ wwhh::IHttpRequestHeaderCollection **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Headers.CopyTo(Value);
        }

        STDMETHODIMP
        get_Method(
            _COM_Outptr_ wwh::IHttpMethod **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Method.CopyTo(Value);
        }

        STDMETHODIMP
        put_Method(
            _In_ wwh::IHttpMethod *Value) override
        {
            if (!Value)
                return HttpOriginate(E_POINTER, L"value");
            std::scoped_lock Guard(m_Lock);
            m_Method = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Properties(
            _COM_Outptr_ PropertyMapInterface **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Properties.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_RequestUri(
            _COM_Outptr_result_maybenull_ wf::IUriRuntimeClass **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Uri.CopyTo(Value);
        }

        STDMETHODIMP
        put_RequestUri(
            _In_ wf::IUriRuntimeClass *Value) override
        {
            if (!Value)
                return HttpOriginate(E_POINTER, L"value");
            std::scoped_lock Guard(m_Lock);
            m_Uri = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_TransportInformation(
            _COM_Outptr_ wwh::IHttpTransportInformation **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Transport.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_PrivacyAnnotation(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_PrivacyAnnotation.CopyTo(Value);
        }

        STDMETHODIMP
        put_PrivacyAnnotation(
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Guard(m_Lock);
            return m_PrivacyAnnotation.Duplicate(Value);
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Closable;
            rt::ComPtr<wwh::IHttpContent> Content;

            if (m_Closed.exchange(true))
                return S_OK;
            {
                std::scoped_lock Guard(m_Lock);
                Content = m_Content;
            }
            if (Content && SUCCEEDED(Content->QueryInterface(__uuidof(wf::IClosable), Closable.PutVoid())))
                Closable->Close();
            return S_OK;
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            rt::ComPtr<wwh::IHttpMethod> Method;
            rt::ComPtr<wf::IUriRuntimeClass> Uri;
            rt::ComPtr<wwh::IHttpContent> Content;
            std::wstring Text;
            std::wstring Part;

            if (!Value)
                return E_POINTER;
            {
                std::scoped_lock Guard(m_Lock);
                Method = m_Method;
                Uri = m_Uri;
                Content = m_Content;
            }
            try
            {
                Text.append(L"Method: ");
                HttpObjectText(Method.Get(), Part);
                Text.append(Part);
                Text.append(L", RequestUri: '");
                if (Uri)
                {
                    rt::ComPtr<wf::IUriRuntimeClassWithAbsoluteCanonicalUri> Canonical;
                    rt::String UriText;
                    if (SUCCEEDED(Uri->QueryInterface(__uuidof(wf::IUriRuntimeClassWithAbsoluteCanonicalUri), Canonical.PutVoid())))
                        Canonical->get_AbsoluteCanonicalUri(UriText.Put());
                    else
                        Uri->get_AbsoluteUri(UriText.Put());
                    Text.append(UriText.View());
                }
                else
                {
                    Text.append(L"<null>");
                }
                Text.append(L"', Content: ");
                Text.append(Content ? HttpClassName(Content.Get()) : std::wstring(L"<null>"));
                Text.append(L", TransportInformation:\r\n");
                HttpObjectText(static_cast<wf::IStringable *>(m_Transport.Get()), Part);
                Text.append(Part);
                Text.append(L", Headers:\r\n");
                HttpHeaderBlock(m_Headers.Get(), Part);
                Text.append(Part);
                AppendContentHeaders(Content.Get(), Text);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeString(Text, Value);
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<wwh::IHttpMethod> m_Method;
        rt::ComPtr<wf::IUriRuntimeClass> m_Uri;
        rt::ComPtr<wwh::IHttpContent> m_Content;
        rt::ComPtr<wwhh::IHttpRequestHeaderCollection> m_Headers;
        rt::ComPtr<PropertyMap> m_Properties;
        rt::ComPtr<TransportInformation> m_Transport;
        rt::String m_PrivacyAnnotation;
        std::atomic<bool> m_Sent{ false };
        std::atomic<bool> m_Closed{ false };
    };

    class ResponseMessage final : public rt::Object<ResponseMessage, wwh::IHttpResponseMessage, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpResponseMessage"; }

        HRESULT
        Initialize(
            _In_ wwh::HttpStatusCode Status)
        {
            rt::ComPtr<IInspectable> Collection;

            m_Status = Status;
            HRESULT Result = HttpCreateHeaderCollection(HeaderOwner::Response, Collection.Put());
            if (FAILED(Result))
                return Result;
            return Collection->QueryInterface(__uuidof(wwhh::IHttpResponseHeaderCollection), m_Headers.PutVoid());
        }

        STDMETHODIMP
        get_Content(
            _COM_Outptr_result_maybenull_ wwh::IHttpContent **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Content.CopyTo(Value);
        }

        STDMETHODIMP
        put_Content(
            _In_opt_ wwh::IHttpContent *Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_Content = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Headers(
            _COM_Outptr_ wwhh::IHttpResponseHeaderCollection **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Headers.CopyTo(Value);
        }

        STDMETHODIMP
        get_IsSuccessStatusCode(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            *Value = m_Status >= 200 && m_Status <= 299;
            return S_OK;
        }

        STDMETHODIMP
        get_ReasonPhrase(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Reason.CopyTo(Value);
        }

        STDMETHODIMP
        put_ReasonPhrase(
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Guard(m_Lock);
            return m_Reason.Duplicate(Value);
        }

        STDMETHODIMP
        get_RequestMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpRequestMessage **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Request.CopyTo(Value);
        }

        STDMETHODIMP
        put_RequestMessage(
            _In_opt_ wwh::IHttpRequestMessage *Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_Request = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Source(
            _Out_ wwh::HttpResponseMessageSource *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            *Value = m_Source;
            return S_OK;
        }

        STDMETHODIMP
        put_Source(
            _In_ wwh::HttpResponseMessageSource Value) override
        {
            if (static_cast<UINT32>(Value) > wwh::HttpResponseMessageSource_Network)
                return HttpOriginate(E_INVALIDARG, L"value");
            std::scoped_lock Guard(m_Lock);
            m_Source = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_StatusCode(
            _Out_ wwh::HttpStatusCode *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            *Value = m_Status;
            return S_OK;
        }

        STDMETHODIMP
        put_StatusCode(
            _In_ wwh::HttpStatusCode Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_Status = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Version(
            _Out_ wwh::HttpVersion *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            *Value = m_Version;
            return S_OK;
        }

        STDMETHODIMP
        put_Version(
            _In_ wwh::HttpVersion Value) override
        {
            if (static_cast<UINT32>(Value) > wwh::HttpVersion_Http20)
                return HttpOriginate(E_INVALIDARG, L"value");
            std::scoped_lock Guard(m_Lock);
            m_Version = Value;
            return S_OK;
        }

        /* A failed check closes the response, which closes its content */
        STDMETHODIMP
        EnsureSuccessStatusCode(
            _COM_Outptr_ wwh::IHttpResponseMessage **Result) override
        {
            boolean Success = FALSE;
            bool HasContent;
            wwh::HttpStatusCode Status;
            rt::String Reason;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            get_IsSuccessStatusCode(&Success);
            if (Success)
            {
                *Result = this;
                AddRef();
                return S_OK;
            }
            {
                std::scoped_lock Guard(m_Lock);
                HasContent = m_Content != nullptr;
                Status = m_Status;
                Reason.Duplicate(m_Reason.Get());
            }
            if (HasContent)
                Close();
            return HttpStatusError(Status, Reason.Get());
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Closable;
            rt::ComPtr<wwh::IHttpContent> Content;

            if (m_Closed.exchange(true))
                return S_OK;
            {
                std::scoped_lock Guard(m_Lock);
                Content = m_Content;
            }
            if (Content && SUCCEEDED(Content->QueryInterface(__uuidof(wf::IClosable), Closable.PutVoid())))
                Closable->Close();
            return S_OK;
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            rt::ComPtr<wwh::IHttpContent> Content;
            std::wstring Text;
            std::wstring Part;
            wwh::HttpStatusCode Status;
            wwh::HttpVersion Version;

            if (!Value)
                return E_POINTER;
            try
            {
                {
                    std::scoped_lock Guard(m_Lock);
                    Content = m_Content;
                    Status = m_Status;
                    Version = m_Version;
                    Text.append(L"StatusCode: ");
                    Text.append(std::to_wstring(static_cast<UINT32>(Status)));
                    Text.append(L", ReasonPhrase: '");
                    Text.append(m_Reason.View());
                }
                Text.append(L"', Version: ");
                Text.append(std::to_wstring(static_cast<UINT32>(Version)));
                Text.append(L", Content: ");
                Text.append(Content ? HttpClassName(Content.Get()) : std::wstring(L"<null>"));
                Text.append(L", Headers:\r\n");
                HttpHeaderBlock(m_Headers.Get(), Part);
                Text.append(Part);
                AppendContentHeaders(Content.Get(), Text);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeString(Text, Value);
        }

    private:
        std::mutex m_Lock;
        wwh::HttpStatusCode m_Status = wwh::HttpStatusCode_Ok;
        wwh::HttpVersion m_Version = wwh::HttpVersion_None;
        wwh::HttpResponseMessageSource m_Source = wwh::HttpResponseMessageSource_None;
        rt::String m_Reason;
        rt::ComPtr<wwh::IHttpContent> m_Content;
        rt::ComPtr<wwh::IHttpRequestMessage> m_Request;
        rt::ComPtr<wwhh::IHttpResponseHeaderCollection> m_Headers;
        std::atomic<bool> m_Closed{ false };
    };

    class RequestFactory final : public rt::ActivationFactory<RequestFactory, wwh::IHttpRequestMessageFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpRequestMessage"; }

        /* GET with no address */
        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            rt::ComPtr<wwh::IHttpMethod> Get;
            rt::ComPtr<RequestMessage> Created;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            HRESULT Status = HttpStandardMethod(L"GET", Get.Put());
            if (FAILED(Status))
                return Status;
            Created = rt::Make<RequestMessage>();
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->Initialize(Get.Get());
            if (FAILED(Status))
                return Status;
            *Instance = Created->Identity();
            (*Instance)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        Create(
            _In_ wwh::IHttpMethod *Method,
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ wwh::IHttpRequestMessage **Value) override
        {
            if (!Value)
                return E_POINTER;
            return HttpCreateRequest(Method, Uri, Value);
        }
    };

    class ResponseFactory final : public rt::ActivationFactory<ResponseFactory, wwh::IHttpResponseMessageFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpResponseMessage"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            rt::ComPtr<wwh::IHttpResponseMessage> Created;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            HRESULT Status = HttpCreateResponse(wwh::HttpStatusCode_Ok, Created.Put());
            if (FAILED(Status))
                return Status;
            return Created->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
        }

        STDMETHODIMP
        Create(
            _In_ wwh::HttpStatusCode StatusCode,
            _COM_Outptr_ wwh::IHttpResponseMessage **Value) override
        {
            if (!Value)
                return E_POINTER;
            return HttpCreateResponse(StatusCode, Value);
        }
    };
}

HRESULT
HttpCreateRequest(
    _In_ wwh::IHttpMethod *Method,
    _In_opt_ wf::IUriRuntimeClass *Uri,
    _COM_Outptr_ wwh::IHttpRequestMessage **Request)
{
    *Request = nullptr;
    rt::ComPtr<RequestMessage> Created = rt::Make<RequestMessage>();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->Initialize(Method);
    if (SUCCEEDED(Status))
        Status = Created->put_RequestUri(Uri);
    if (FAILED(Status))
        return Status;
    *Request = Created.Detach();
    return S_OK;
}

HRESULT
HttpCreateResponse(
    _In_ wwh::HttpStatusCode Status,
    _COM_Outptr_ wwh::IHttpResponseMessage **Response)
{
    *Response = nullptr;
    rt::ComPtr<ResponseMessage> Created = rt::Make<ResponseMessage>();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Result = Created->Initialize(Status);
    if (FAILED(Result))
        return Result;
    *Response = Created.Detach();
    return S_OK;
}

HRESULT
HttpStatusError(
    _In_ wwh::HttpStatusCode Status,
    _In_opt_ HSTRING Reason)
{
    const HRESULT Error = HttpStatusErrorBase | static_cast<HRESULT>(Status);
    std::wstring Message;

    try
    {
        Message = L"Response status code does not indicate success: " + std::to_wstring(static_cast<UINT32>(Status)) + L" (";
        Message.append(rt::View(Reason));
        Message.append(L").");
    }
    catch (...)
    {
        return Error;
    }
    return HttpOriginate(Error, Message.c_str());
}

HRESULT
HttpClaimRequest(
    _In_ wwh::IHttpRequestMessage *Request)
{
    rt::ComPtr<IRequestSendState> State;

    if (FAILED(Request->QueryInterface(__uuidof(IRequestSendState), State.PutVoid())))
        return S_OK;
    return State->Claim();
}

HRESULT
HttpCreateRequestFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<RequestFactory>(Factory);
}

HRESULT
HttpCreateResponseFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<ResponseFactory>(Factory);
}
