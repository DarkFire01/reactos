/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HttpBaseProtocolFilter and its cache control
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

using ValidationHandler = wf::ITypedEventHandler<wwhf::HttpBaseProtocolFilter *, wwhf::HttpServerCustomValidationRequestedEventArgs *>;

namespace
{
    /* Certificate errors a caller may choose to ignore */
    bool
    IsIgnorableError(
        _In_ wscc::ChainValidationResult Value)
    {
        switch (Value)
        {
            case wscc::ChainValidationResult_Untrusted:
            case wscc::ChainValidationResult_Expired:
            case wscc::ChainValidationResult_IncompleteChain:
            case wscc::ChainValidationResult_WrongUsage:
            case wscc::ChainValidationResult_InvalidName:
            case wscc::ChainValidationResult_RevocationInformationMissing:
            case wscc::ChainValidationResult_RevocationFailure:
                return true;
            default:
                return false;
        }
    }

    HRESULT
    CheckIgnorable(
        _In_ wscc::ChainValidationResult Value)
    {
        if (!IsIgnorableError(Value))
            return HttpOriginate(E_INVALIDARG, L"item");
        return S_OK;
    }

    /* IVector that refuses errors that cannot be ignored */
    class IgnorableErrorList final : public rt::Object<IgnorableErrorList, CertificateErrorVector, wfc::IIterable<wscc::ChainValidationResult>>
    {
        using Inner = HttpVector<wscc::ChainValidationResult>;

    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<CertificateErrorVector>::Value; }

        IgnorableErrorList() : m_Items(rt::Make<Inner>())
        {
        }

        bool Valid() const { return m_Items != nullptr; }

        std::vector<wscc::ChainValidationResult> Items() { return m_Items->Items(); }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Out_ wscc::ChainValidationResult *Item) override
        {
            return m_Items->GetAt(Index, Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            return m_Items->get_Size(Size);
        }

        STDMETHODIMP
        GetView(
            _COM_Outptr_ wfc::IVectorView<wscc::ChainValidationResult> **View) override
        {
            return m_Items->GetView(View);
        }

        STDMETHODIMP
        IndexOf(
            _In_ wscc::ChainValidationResult Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            return m_Items->IndexOf(Value, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            _In_ UINT32 Index,
            _In_ wscc::ChainValidationResult Item) override
        {
            HRESULT Status = CheckIgnorable(Item);
            if (FAILED(Status))
                return Status;
            return m_Items->SetAt(Index, Item);
        }

        STDMETHODIMP
        InsertAt(
            _In_ UINT32 Index,
            _In_ wscc::ChainValidationResult Item) override
        {
            HRESULT Status = CheckIgnorable(Item);
            if (FAILED(Status))
                return Status;
            return m_Items->InsertAt(Index, Item);
        }

        STDMETHODIMP
        RemoveAt(
            _In_ UINT32 Index) override
        {
            return m_Items->RemoveAt(Index);
        }

        STDMETHODIMP
        Append(
            _In_ wscc::ChainValidationResult Item) override
        {
            HRESULT Status = CheckIgnorable(Item);
            if (FAILED(Status))
                return Status;
            return m_Items->Append(Item);
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            return m_Items->RemoveAtEnd();
        }

        STDMETHODIMP
        Clear() override
        {
            return m_Items->Clear();
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wscc::ChainValidationResult *Items,
            _Out_ UINT32 *Actual) override
        {
            return m_Items->GetMany(Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            _In_ UINT32 Count,
            _In_reads_(Count) wscc::ChainValidationResult *Items) override
        {
            if (Count && !Items)
                return E_POINTER;
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                HRESULT Status = CheckIgnorable(Items[Index]);
                if (FAILED(Status))
                    return Status;
            }
            return m_Items->ReplaceAll(Count, Items);
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<wscc::ChainValidationResult> **Iterator) override
        {
            return m_Items->First(Iterator);
        }

    private:
        rt::ComPtr<Inner> m_Items;
    };

    class CacheControl final : public rt::Object<CacheControl, wwhf::IHttpCacheControl>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Filters.HttpCacheControl"; }

        STDMETHODIMP
        get_ReadBehavior(
            _Out_ wwhf::HttpCacheReadBehavior *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Read;
            return S_OK;
        }

        STDMETHODIMP
        put_ReadBehavior(
            _In_ wwhf::HttpCacheReadBehavior Value) override
        {
            if (static_cast<UINT32>(Value) > wwhf::HttpCacheReadBehavior_NoCache)
                return HttpOriginate(E_INVALIDARG, L"value");
            m_Read = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_WriteBehavior(
            _Out_ wwhf::HttpCacheWriteBehavior *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Write;
            return S_OK;
        }

        STDMETHODIMP
        put_WriteBehavior(
            _In_ wwhf::HttpCacheWriteBehavior Value) override
        {
            if (static_cast<UINT32>(Value) > wwhf::HttpCacheWriteBehavior_NoCache)
                return HttpOriginate(E_INVALIDARG, L"value");
            m_Write = Value;
            return S_OK;
        }

    private:
        std::atomic<wwhf::HttpCacheReadBehavior> m_Read{ wwhf::HttpCacheReadBehavior_Default };
        std::atomic<wwhf::HttpCacheWriteBehavior> m_Write{ wwhf::HttpCacheWriteBehavior_Default };
    };

    /*
     * Settings are read when a request is sent. The session is made by the first send; the protocol
     * version and credentials cannot change once it exists.
     */
    class BaseProtocolFilter final
        : public rt::Object<BaseProtocolFilter, wwhf::IHttpBaseProtocolFilter, wwhf::IHttpBaseProtocolFilter2, wwhf::IHttpBaseProtocolFilter3,
                            wwhf::IHttpBaseProtocolFilter4, wwhf::IHttpBaseProtocolFilter5, wwhf::IHttpFilter, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Filters.HttpBaseProtocolFilter"; }

        HRESULT
        Initialize(
            _In_opt_ IInspectable *User)
        {
            m_Errors = rt::Make<IgnorableErrorList>();
            m_Cache = rt::Make<CacheControl>();
            if (!m_Errors || !m_Errors->Valid() || !m_Cache)
                return E_OUTOFMEMORY;
            m_User = User;
            return S_OK;
        }

        STDMETHODIMP
        get_AllowAutoRedirect(
            _Out_ boolean *Value) override
        {
            return GetFlag(m_AllowAutoRedirect, Value);
        }

        STDMETHODIMP
        put_AllowAutoRedirect(
            _In_ boolean Value) override
        {
            return PutFlag(m_AllowAutoRedirect, Value);
        }

        STDMETHODIMP
        get_AllowUI(
            _Out_ boolean *Value) override
        {
            return GetFlag(m_AllowUI, Value);
        }

        STDMETHODIMP
        put_AllowUI(
            _In_ boolean Value) override
        {
            return PutFlag(m_AllowUI, Value);
        }

        STDMETHODIMP
        get_AutomaticDecompression(
            _Out_ boolean *Value) override
        {
            return GetFlag(m_AutomaticDecompression, Value);
        }

        STDMETHODIMP
        put_AutomaticDecompression(
            _In_ boolean Value) override
        {
            return PutFlag(m_AutomaticDecompression, Value);
        }

        STDMETHODIMP
        get_CacheControl(
            _COM_Outptr_ wwhf::IHttpCacheControl **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            *Value = m_Cache.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        /* There is no cookie manager behind this filter */
        STDMETHODIMP
        get_CookieManager(
            _COM_Outptr_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_ClientCertificate(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_ClientCertificate.CopyTo(Value);
        }

        STDMETHODIMP
        put_ClientCertificate(
            _In_opt_ IInspectable *Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_ClientCertificate = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IgnorableServerCertificateErrors(
            _COM_Outptr_ CertificateErrorVector **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            *Value = m_Errors.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_MaxConnectionsPerServer(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            *Value = m_MaxConnections;
            return S_OK;
        }

        STDMETHODIMP
        put_MaxConnectionsPerServer(
            _In_ UINT32 Value) override
        {
            if (m_Closed)
                return RO_E_CLOSED;
            if (Value < 2 || Value > 128)
                return HttpOriginate(E_INVALIDARG, L"value");
            std::scoped_lock Guard(m_Lock);
            m_MaxConnections = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_ProxyCredential(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            return GetCredential(m_ProxyCredential, Value);
        }

        STDMETHODIMP
        put_ProxyCredential(
            _In_opt_ IInspectable *Value) override
        {
            return PutCredential(m_ProxyCredential, Value);
        }

        STDMETHODIMP
        get_ServerCredential(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            return GetCredential(m_ServerCredential, Value);
        }

        STDMETHODIMP
        put_ServerCredential(
            _In_opt_ IInspectable *Value) override
        {
            return PutCredential(m_ServerCredential, Value);
        }

        STDMETHODIMP
        get_UseProxy(
            _Out_ boolean *Value) override
        {
            return GetFlag(m_UseProxy, Value);
        }

        STDMETHODIMP
        put_UseProxy(
            _In_ boolean Value) override
        {
            return PutFlag(m_UseProxy, Value);
        }

        STDMETHODIMP
        get_MaxVersion(
            _Out_ wwh::HttpVersion *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            *Value = m_MaxVersion;
            return S_OK;
        }

        STDMETHODIMP
        put_MaxVersion(
            _In_ wwh::HttpVersion Value) override
        {
            if (m_Closed)
                return RO_E_CLOSED;
            if (Value < wwh::HttpVersion_Http10 || Value > wwh::HttpVersion_Http20)
                return HttpOriginate(E_INVALIDARG, L"value");
            std::scoped_lock Guard(m_Lock);
            if (Value != m_MaxVersion && m_Session)
                return HttpOriginate(E_INVALIDARG, nullptr);
            m_MaxVersion = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_CookieUsageBehavior(
            _Out_ wwhf::HttpCookieUsageBehavior *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            *Value = m_CookieUsage;
            return S_OK;
        }

        STDMETHODIMP
        put_CookieUsageBehavior(
            _In_ wwhf::HttpCookieUsageBehavior Value) override
        {
            if (m_Closed)
                return RO_E_CLOSED;
            if (Value != wwhf::HttpCookieUsageBehavior_Default && Value != wwhf::HttpCookieUsageBehavior_NoCookies)
                return HttpOriginate(E_INVALIDARG, L"value");
            std::scoped_lock Guard(m_Lock);
            m_CookieUsage = Value;
            return S_OK;
        }

        /* Handlers are kept but never called: certificates are not passed up for custom checks */
        STDMETHODIMP
        add_ServerCustomValidationRequested(
            _In_ ValidationHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Validation.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ServerCustomValidationRequested(
            _In_ EventRegistrationToken Token) override
        {
            return m_Validation.Remove(Token);
        }

        STDMETHODIMP
        ClearAuthenticationCache() override
        {
            return S_OK;
        }

        STDMETHODIMP
        get_User(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            return m_User.CopyTo(Value);
        }

        STDMETHODIMP
        SendRequestAsync(
            _In_ wwh::IHttpRequestMessage *Request,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            rt::ComPtr<wf::IUriRuntimeClass> Uri;
            rt::String Scheme;
            std::shared_ptr<HttpTransport> Session;
            HttpFilterSettings Settings;
            rt::ComPtr<HttpOperation<HttpResponseOperation>> Op;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Request)
                return HttpOriginate(E_POINTER, L"request");
            if (m_Closed)
                return RO_E_CLOSED;

            HRESULT Status = OpenSession(Session);
            if (FAILED(Status))
                return Status;

            Status = Request->get_RequestUri(Uri.Put());
            if (FAILED(Status))
                return Status;
            if (!Uri)
                return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);
            Status = Uri->get_SchemeName(Scheme.Put());
            if (FAILED(Status))
                return Status;
            if (!HttpEqualsNoCase(Scheme.View(), L"http") && !HttpEqualsNoCase(Scheme.View(), L"https"))
                return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);

            try
            {
                std::scoped_lock Guard(m_Lock);
                Settings.AllowAutoRedirect = m_AllowAutoRedirect;
                Settings.AutomaticDecompression = m_AutomaticDecompression;
                Settings.UseProxy = m_UseProxy;
                Settings.NoCookies = m_CookieUsage == wwhf::HttpCookieUsageBehavior_NoCookies;
                Settings.MaxConnectionsPerServer = m_MaxConnections;
                Settings.IgnorableErrors = m_Errors->Items();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;
            rt::ComPtr<wwh::IHttpRequestMessage> Held(Request);
            Status = HttpQueueWork([Session, Settings, Held, Op]() { HttpSendRequest(Session, Settings, Held, Op); });
            if (FAILED(Status))
            {
                Op->Fail(Status);
                (*Operation)->Release();
                *Operation = nullptr;
                return Status;
            }
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            std::shared_ptr<HttpTransport> Session;

            if (m_Closed.exchange(true))
                return S_OK;
            {
                std::scoped_lock Guard(m_Lock);
                Session = std::move(m_Session);
            }
            if (Session)
                HttpCloseTransport(*Session);
            return S_OK;
        }

    private:
        HRESULT
        GetFlag(
            _In_ const bool &Flag,
            _Out_ boolean *Value)
        {
            if (!Value)
                return E_POINTER;
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            *Value = Flag;
            return S_OK;
        }

        HRESULT
        PutFlag(
            _Inout_ bool &Flag,
            _In_ boolean Value)
        {
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            Flag = Value != FALSE;
            return S_OK;
        }

        HRESULT
        GetCredential(
            _In_ const rt::ComPtr<IInspectable> &Credential,
            _COM_Outptr_result_maybenull_ IInspectable **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            return Credential.CopyTo(Value);
        }

        HRESULT
        PutCredential(
            _Inout_ rt::ComPtr<IInspectable> &Credential,
            _In_opt_ IInspectable *Value)
        {
            if (m_Closed)
                return RO_E_CLOSED;
            std::scoped_lock Guard(m_Lock);
            if (Credential.Get() != Value && m_Session)
                return HttpOriginate(E_INVALIDARG, nullptr);
            Credential = Value;
            return S_OK;
        }

        HRESULT
        OpenSession(
            _Out_ std::shared_ptr<HttpTransport> &Session)
        {
            std::scoped_lock Guard(m_Lock);

            if (!m_Session)
            {
                HRESULT Status = HttpOpenTransport(m_UseProxy, m_Session);
                if (FAILED(Status))
                    return Status;
            }
            Session = m_Session;
            return S_OK;
        }

        std::mutex m_Lock;
        std::atomic<bool> m_Closed{ false };
        bool m_AllowAutoRedirect = true;
        bool m_AllowUI = true;
        bool m_AutomaticDecompression = true;
        bool m_UseProxy = true;
        UINT32 m_MaxConnections = 6;
        wwh::HttpVersion m_MaxVersion = wwh::HttpVersion_Http20;
        wwhf::HttpCookieUsageBehavior m_CookieUsage = wwhf::HttpCookieUsageBehavior_Default;
        rt::ComPtr<IInspectable> m_ClientCertificate;
        rt::ComPtr<IInspectable> m_ServerCredential;
        rt::ComPtr<IInspectable> m_ProxyCredential;
        rt::ComPtr<IInspectable> m_User;
        rt::ComPtr<IgnorableErrorList> m_Errors;
        rt::ComPtr<CacheControl> m_Cache;
        std::shared_ptr<HttpTransport> m_Session;
        rt::EventSource<ValidationHandler> m_Validation;
    };

    HRESULT
    MakeFilter(
        _In_opt_ IInspectable *User,
        _Out_ rt::ComPtr<BaseProtocolFilter> &Filter)
    {
        Filter = rt::Make<BaseProtocolFilter>();
        if (!Filter)
            return E_OUTOFMEMORY;
        return Filter->Initialize(User);
    }

    class FilterFactory final : public rt::ActivationFactory<FilterFactory, wwhf::IHttpBaseProtocolFilterStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Filters.HttpBaseProtocolFilter"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            rt::ComPtr<BaseProtocolFilter> Created;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            HRESULT Status = MakeFilter(nullptr, Created);
            if (FAILED(Status))
                return Status;
            *Instance = Created->Identity();
            (*Instance)->AddRef();
            return S_OK;
        }

        /* The filter does not act as the user; it only remembers it */
        STDMETHODIMP
        CreateForUser(
            _In_ IInspectable *User,
            _COM_Outptr_ wwhf::IHttpBaseProtocolFilter **Result) override
        {
            rt::ComPtr<BaseProtocolFilter> Created;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!User)
                return HttpOriginate(E_INVALIDARG, L"user");
            HRESULT Status = MakeFilter(User, Created);
            if (FAILED(Status))
                return Status;
            *Result = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
HttpCreateFilter(
    _COM_Outptr_ wwhf::IHttpFilter **Filter)
{
    rt::ComPtr<BaseProtocolFilter> Created;

    *Filter = nullptr;
    HRESULT Status = MakeFilter(nullptr, Created);
    if (FAILED(Status))
        return Status;
    *Filter = Created.Detach();
    return S_OK;
}

HRESULT
HttpCreateFilterFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<FilterFactory>(Factory);
}
