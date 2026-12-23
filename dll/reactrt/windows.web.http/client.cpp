/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HttpClient and the results of its Try methods
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

namespace
{
    using ResponseProgressHandler = wf::IAsyncOperationProgressHandler<wwh::HttpResponseMessage *, wwh::HttpProgress>;

    /* What every Try result carries: the outcome, the request and the response when there was one */
    struct ResultCore
    {
        HRESULT Error = S_OK;
        rt::ComPtr<wwh::IHttpRequestMessage> Request;
        rt::ComPtr<wwh::IHttpResponseMessage> Response;

        HRESULT
        GetError(
            _Out_ HRESULT *Value) const
        {
            if (!Value)
                return E_POINTER;
            *Value = Error;
            return S_OK;
        }

        HRESULT
        GetSucceeded(
            _Out_ boolean *Value) const
        {
            if (!Value)
                return E_POINTER;
            *Value = SUCCEEDED(Error);
            return S_OK;
        }

        HRESULT
        GetRequest(
            _COM_Outptr_result_maybenull_ wwh::IHttpRequestMessage **Value) const
        {
            if (!Value)
                return E_POINTER;
            return Request.CopyTo(Value);
        }

        HRESULT
        GetResponse(
            _COM_Outptr_result_maybenull_ wwh::IHttpResponseMessage **Value) const
        {
            if (!Value)
                return E_POINTER;
            return Response.CopyTo(Value);
        }

        /* The text the plain request result shows; the typed results add their value after it */
        HRESULT
        Text(
            _Out_ std::wstring &Out) const
        {
            std::wstring Part;
            wchar_t Number[12];

            Out.clear();
            try
            {
                Out.append(L"Succeeded: ");
                Out.append(SUCCEEDED(Error) ? L"TRUE\r\n" : L"FALSE\r\n");

                HRESULT Status = HttpObjectText(Request.Get(), Part);
                if (FAILED(Status))
                    return Status;
                Out.append(L"Request Message:\r\n");
                Out.append(Part);
                Out.append(L"\r\n");

                if (Response)
                {
                    Status = HttpObjectText(Response.Get(), Part);
                    if (FAILED(Status))
                        return Status;
                    Out.append(L"Response Message:\r\n");
                    Out.append(Part);
                    Out.append(L"\r\n");
                }
                else
                {
                    Out.append(L"Response Message: <null>\r\n");
                }

                if (_ultow_s(static_cast<ULONG>(Error), Number, ARRAYSIZE(Number), 16))
                    return E_FAIL;
                Out.append(L"ExtendedError: ");
                Out.append(Number);
                Out.append(L"\r\n");
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }
    };

    HRESULT
    ReturnText(
        _In_ const std::wstring &Text,
        _Out_ HSTRING *Value)
    {
        rt::String Result;

        HRESULT Status = Result.Set(Text);
        if (FAILED(Status))
            return Status;
        *Value = Result.Detach();
        return S_OK;
    }

    class RequestResult final : public rt::Object<RequestResult, wwh::IHttpRequestResult, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Web_Http_HttpRequestResult; }

        explicit RequestResult(
            _In_ ResultCore Core) : m_Core(std::move(Core))
        {
        }

        STDMETHODIMP get_ExtendedError(_Out_ HRESULT *Value) override { return m_Core.GetError(Value); }
        STDMETHODIMP get_Succeeded(_Out_ boolean *Value) override { return m_Core.GetSucceeded(Value); }

        STDMETHODIMP
        get_RequestMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpRequestMessage **Value) override
        {
            return m_Core.GetRequest(Value);
        }

        STDMETHODIMP
        get_ResponseMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpResponseMessage **Value) override
        {
            return m_Core.GetResponse(Value);
        }

        STDMETHODIMP Close() override { return S_OK; }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Core.Text(Text);
            return FAILED(Status) ? Status : ReturnText(Text, Value);
        }

    private:
        ResultCore m_Core;
    };

    class BufferResult final : public rt::Object<BufferResult, wwh::IHttpGetBufferResult, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Web_Http_HttpGetBufferResult; }

        BufferResult(
            _In_ ResultCore Core,
            _In_opt_ wss::IBuffer *Value) : m_Core(std::move(Core)), m_Value(Value)
        {
        }

        STDMETHODIMP get_ExtendedError(_Out_ HRESULT *Value) override { return m_Core.GetError(Value); }
        STDMETHODIMP get_Succeeded(_Out_ boolean *Value) override { return m_Core.GetSucceeded(Value); }

        STDMETHODIMP
        get_RequestMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpRequestMessage **Value) override
        {
            return m_Core.GetRequest(Value);
        }

        STDMETHODIMP
        get_ResponseMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpResponseMessage **Value) override
        {
            return m_Core.GetResponse(Value);
        }

        STDMETHODIMP
        get_Value(
            _COM_Outptr_result_maybenull_ wss::IBuffer **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Value.CopyTo(Value);
        }

        STDMETHODIMP Close() override { return S_OK; }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;
            UINT32 Capacity = 0;
            UINT32 Length = 0;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Core.Text(Text);
            if (FAILED(Status))
                return Status;
            try
            {
                if (m_Value)
                {
                    Status = m_Value->get_Capacity(&Capacity);
                    if (SUCCEEDED(Status))
                        Status = m_Value->get_Length(&Length);
                    if (FAILED(Status))
                        return Status;
                    Text.append(L"Buffer Capacity: " + std::to_wstring(Capacity) + L"\r\n");
                    Text.append(L"Buffer Length: " + std::to_wstring(Length) + L"\r\n");
                }
                else
                {
                    Text.append(L"Buffer Capacity: <null>\r\nBuffer Length: <null>\r\n");
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return ReturnText(Text, Value);
        }

    private:
        ResultCore m_Core;
        rt::ComPtr<wss::IBuffer> m_Value;
    };

    class StreamResult final : public rt::Object<StreamResult, wwh::IHttpGetInputStreamResult, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Web_Http_HttpGetInputStreamResult; }

        StreamResult(
            _In_ ResultCore Core,
            _In_opt_ wss::IInputStream *Value) : m_Core(std::move(Core)), m_Value(Value)
        {
        }

        STDMETHODIMP get_ExtendedError(_Out_ HRESULT *Value) override { return m_Core.GetError(Value); }
        STDMETHODIMP get_Succeeded(_Out_ boolean *Value) override { return m_Core.GetSucceeded(Value); }

        STDMETHODIMP
        get_RequestMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpRequestMessage **Value) override
        {
            return m_Core.GetRequest(Value);
        }

        STDMETHODIMP
        get_ResponseMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpResponseMessage **Value) override
        {
            return m_Core.GetResponse(Value);
        }

        STDMETHODIMP
        get_Value(
            _COM_Outptr_result_maybenull_ wss::IInputStream **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Value.CopyTo(Value);
        }

        STDMETHODIMP Close() override { return S_OK; }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Core.Text(Text);
            if (FAILED(Status))
                return Status;
            try
            {
                Text.append(m_Value ? L"Stream Value: <not null>\r\n" : L"Stream Value: <null>\r\n");
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return ReturnText(Text, Value);
        }

    private:
        ResultCore m_Core;
        rt::ComPtr<wss::IInputStream> m_Value;
    };

    class StringResult final : public rt::Object<StringResult, wwh::IHttpGetStringResult, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Web_Http_HttpGetStringResult; }

        StringResult(
            _In_ ResultCore Core,
            _In_opt_ HSTRING Value) : m_Core(std::move(Core))
        {
            m_Value.Duplicate(Value);
        }

        STDMETHODIMP get_ExtendedError(_Out_ HRESULT *Value) override { return m_Core.GetError(Value); }
        STDMETHODIMP get_Succeeded(_Out_ boolean *Value) override { return m_Core.GetSucceeded(Value); }

        STDMETHODIMP
        get_RequestMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpRequestMessage **Value) override
        {
            return m_Core.GetRequest(Value);
        }

        STDMETHODIMP
        get_ResponseMessage(
            _COM_Outptr_result_maybenull_ wwh::IHttpResponseMessage **Value) override
        {
            return m_Core.GetResponse(Value);
        }

        STDMETHODIMP
        get_Value(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Value.CopyTo(Value);
        }

        STDMETHODIMP Close() override { return S_OK; }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Core.Text(Text);
            if (FAILED(Status))
                return Status;
            try
            {
                if (m_Value.Empty())
                {
                    Text.append(L"String Value: <null>\r\n");
                }
                else
                {
                    Text.append(L"String Value:\r\n");
                    Text.append(m_Value.View());
                    Text.append(L"\r\n");
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return ReturnText(Text, Value);
        }

    private:
        ResultCore m_Core;
        rt::String m_Value;
    };

    /* What the client does with the response once the filter hands it over */
    enum class Finish
    {
        Headers,
        Content,
        Text,
        Buffer,
        Stream
    };

    /* Fails the call the way EnsureSuccessStatusCode would, without closing the response */
    HRESULT
    CheckSuccess(
        _In_ wwh::IHttpResponseMessage *Response)
    {
        boolean Success = FALSE;
        wwh::HttpStatusCode Code = wwh::HttpStatusCode_None;
        rt::String Reason;

        HRESULT Status = Response->get_IsSuccessStatusCode(&Success);
        if (FAILED(Status) || Success)
            return Status;
        Status = Response->get_StatusCode(&Code);
        if (SUCCEEDED(Status))
            Status = Response->get_ReasonPhrase(Reason.Put());
        if (FAILED(Status))
            return Status;
        return HttpStatusError(Code, Reason.Get());
    }

    /* The body of a response and what the client hands out from it */
    struct Payload
    {
        rt::ComPtr<wss::IBuffer> Buffer;
        rt::ComPtr<wss::IInputStream> Stream;
        rt::String Text;
    };

    /* Runs on a worker: waits for the filter, then reads the body as the call asked */
    HRESULT
    CompleteExchange(
        _In_ HttpResponseOperation *Inner,
        _In_ Finish Mode,
        _In_ std::function<void(const wwh::HttpProgress &)> Progress,
        _Out_ rt::ComPtr<wwh::IHttpResponseMessage> &Response,
        _Out_ Payload &Body)
    {
        rt::ComPtr<wwh::IHttpContent> Content;
        rt::ComPtr<wwhh::IHttpContentHeaderCollection> Headers;
        rt::ComPtr<wf::IReference<UINT64>> Expected;
        rt::ComPtr<wss::IBuffer> Loaded;

        Response.Reset();
        HRESULT Status = HttpAwait(Inner, Response.Put());
        if (FAILED(Status) || Mode == Finish::Headers)
            return Status;
        if (Mode != Finish::Content)
        {
            Status = CheckSuccess(Response.Get());
            if (FAILED(Status))
                return Status;
        }

        Status = Response->get_Content(Content.Put());
        if (FAILED(Status) || !Content)
            return Status;
        if (SUCCEEDED(Content->get_Headers(Headers.Put())) && Headers)
            Headers->get_ContentLength(Expected.Put());

        Status = HttpLoadContent(Content.Get(), [&Progress, &Expected](UINT64 Received)
        {
            wwh::HttpProgress Step{};

            Step.Stage = wwh::HttpProgressStage_ReceivingContent;
            Step.BytesReceived = Received;
            Step.TotalBytesToReceive = Expected.Get();
            Progress(Step);
        }, Loaded.Put());
        if (FAILED(Status))
            return Status;

        switch (Mode)
        {
            case Finish::Text:
            {
                std::wstring Text;
                Status = HttpObjectText(Content.Get(), Text);
                if (SUCCEEDED(Status))
                    Status = Body.Text.Set(Text);
                break;
            }
            case Finish::Buffer:
                Body.Buffer = std::move(Loaded);
                break;
            case Finish::Stream:
            {
                rt::ComPtr<ContentStreamOperation> Read;
                Status = Content->ReadAsInputStreamAsync(Read.Put());
                if (SUCCEEDED(Status))
                    Status = HttpAwait(Read.Get(), Body.Stream.Put());
                break;
            }
            default:
                break;
        }
        return Status;
    }

    /*
     * Starts the filter on the request and hands back an operation that ends with whatever
     * Deliver makes from the outcome. Deliver gets the HRESULT, the response and the body.
     */
    template <class Interface>
    HRESULT
    StartExchange(
        _In_ wwhf::IHttpFilter *Filter,
        _In_ wwh::IHttpRequestMessage *Request,
        _In_ Finish Mode,
        _In_ std::function<void(HttpOperation<Interface> *, HRESULT, wwh::IHttpResponseMessage *, Payload &)> Deliver,
        _COM_Outptr_ Interface **Operation)
    {
        rt::ComPtr<HttpOperation<Interface>> Op;
        rt::ComPtr<HttpResponseOperation> Inner;

        HRESULT Status = HttpStartOperation(Op, Operation);
        if (FAILED(Status))
            return Status;

        Status = Filter->SendRequestAsync(Request, Inner.Put());
        if (SUCCEEDED(Status) && !Inner)
            Status = E_UNEXPECTED;
        if (FAILED(Status))
        {
            Payload Nothing;
            Deliver(Op.Get(), Status, nullptr, Nothing);
            return S_OK;
        }

        auto Forward = rt::MakeDelegate<ResponseProgressHandler>([Op](HttpResponseOperation *, wwh::HttpProgress Step) -> HRESULT
        {
            Op->ReportProgress(Step);
            return S_OK;
        });
        if (Forward)
            Inner->put_Progress(Forward.Get());
        Op->SetCancelHook([Inner]()
        {
            rt::ComPtr<wf::IAsyncInfo> Info;
            if (SUCCEEDED(Inner->QueryInterface(__uuidof(wf::IAsyncInfo), Info.PutVoid())))
                Info->Cancel();
        });

        Status = HttpQueueWork([Inner, Op, Mode, Deliver]()
        {
            rt::ComPtr<wwh::IHttpResponseMessage> Response;
            Payload Body;
            auto Report = [&Op](const wwh::HttpProgress &Step) { Op->ReportProgress(Step); };

            HRESULT Outcome = CompleteExchange(Inner.Get(), Mode, Report, Response, Body);
            Deliver(Op.Get(), Outcome, Response.Get(), Body);
        });
        if (FAILED(Status))
        {
            Op->Fail(Status);
            (*Operation)->Release();
            *Operation = nullptr;
        }
        return Status;
    }

    class ClientObject final
        : public rt::Object<ClientObject, wwh::IHttpClient, wwh::IHttpClient2, wwh::IHttpClient3, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Web_Http_HttpClient; }

        HRESULT
        Initialize(
            _In_ wwhf::IHttpFilter *Filter)
        {
            rt::ComPtr<IInspectable> Defaults;

            m_Filter = Filter;
            HRESULT Status = HttpCreateHeaderCollection(HeaderOwner::Request, Defaults.Put());
            if (SUCCEEDED(Status))
                Status = Defaults->QueryInterface(__uuidof(wwhh::IHttpRequestHeaderCollection), m_Defaults.PutVoid());
            return Status;
        }

        /* IHttpClient */

        STDMETHODIMP
        DeleteAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            return SendNew(L"DELETE", Uri, nullptr, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        GetAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            return SendNew(L"GET", Uri, nullptr, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        GetWithOptionAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            return SendNew(L"GET", Uri, nullptr, Option, Operation);
        }

        STDMETHODIMP
        GetBufferAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpBufferOperation **Operation) override
        {
            return Fetch<HttpBufferOperation>(Uri, Finish::Buffer, [](HttpOperation<HttpBufferOperation> *Op, HRESULT Status, wwh::IHttpResponseMessage *, Payload &Body)
            {
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Body.Buffer.Get());
            }, Operation);
        }

        STDMETHODIMP
        GetInputStreamAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpStreamOperation **Operation) override
        {
            return Fetch<HttpStreamOperation>(Uri, Finish::Stream, [](HttpOperation<HttpStreamOperation> *Op, HRESULT Status, wwh::IHttpResponseMessage *, Payload &Body)
            {
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Body.Stream.Get());
            }, Operation);
        }

        STDMETHODIMP
        GetStringAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpStringOperation **Operation) override
        {
            return Fetch<HttpStringOperation>(Uri, Finish::Text, [](HttpOperation<HttpStringOperation> *Op, HRESULT Status, wwh::IHttpResponseMessage *, Payload &Body)
            {
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Body.Text.Get());
            }, Operation);
        }

        STDMETHODIMP
        PostAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            return SendNew(L"POST", Uri, Content, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        PutAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            return SendNew(L"PUT", Uri, Content, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        SendRequestAsync(
            _In_ wwh::IHttpRequestMessage *Request,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            return SendRequestWithOptionAsync(Request, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        SendRequestWithOptionAsync(
            _In_ wwh::IHttpRequestMessage *Request,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpResponseOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Request)
                return HttpOriginate(E_POINTER, L"request");
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpClaimRequest(Request);
            if (FAILED(Status))
                return Status;
            return Send(Request, Option, Operation);
        }

        STDMETHODIMP
        get_DefaultRequestHeaders(
            _COM_Outptr_ wwhh::IHttpRequestHeaderCollection **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            return m_Defaults.CopyTo(Value);
        }

        /* IHttpClient2 */

        STDMETHODIMP
        TryDeleteAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            return TrySendNew(L"DELETE", Uri, nullptr, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        TryGetAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            return TrySendNew(L"GET", Uri, nullptr, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        TryGetAsync2(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            return TrySendNew(L"GET", Uri, nullptr, Option, Operation);
        }

        STDMETHODIMP
        TryGetBufferAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpGetBufferResultOperation **Operation) override
        {
            return TryFetch<HttpGetBufferResultOperation>(Uri, Finish::Buffer, [](ResultCore Core, Payload &Body, wwh::IHttpGetBufferResult **Out)
            {
                return rt::MakeAs<wwh::IHttpGetBufferResult>(new (std::nothrow) BufferResult(std::move(Core), Body.Buffer.Get()), Out);
            }, Operation);
        }

        STDMETHODIMP
        TryGetInputStreamAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpGetStreamResultOperation **Operation) override
        {
            return TryFetch<HttpGetStreamResultOperation>(Uri, Finish::Stream, [](ResultCore Core, Payload &Body, wwh::IHttpGetInputStreamResult **Out)
            {
                return rt::MakeAs<wwh::IHttpGetInputStreamResult>(new (std::nothrow) StreamResult(std::move(Core), Body.Stream.Get()), Out);
            }, Operation);
        }

        STDMETHODIMP
        TryGetStringAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ HttpGetStringResultOperation **Operation) override
        {
            return TryFetch<HttpGetStringResultOperation>(Uri, Finish::Text, [](ResultCore Core, Payload &Body, wwh::IHttpGetStringResult **Out)
            {
                return rt::MakeAs<wwh::IHttpGetStringResult>(new (std::nothrow) StringResult(std::move(Core), Body.Text.Get()), Out);
            }, Operation);
        }

        STDMETHODIMP
        TryPostAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            return TrySendNew(L"POST", Uri, Content, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        TryPutAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            return TrySendNew(L"PUT", Uri, Content, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        TrySendRequestAsync(
            _In_ wwh::IHttpRequestMessage *Request,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            return TrySendRequestAsync2(Request, wwh::HttpCompletionOption_ResponseContentRead, Operation);
        }

        STDMETHODIMP
        TrySendRequestAsync2(
            _In_ wwh::IHttpRequestMessage *Request,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpRequestResultOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Request)
                return HttpOriginate(E_POINTER, L"request");
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpClaimRequest(Request);
            if (FAILED(Status))
                return Status;
            return TrySend(Request, Option, Operation);
        }

        /* IHttpClient3 */

        STDMETHODIMP
        get_DefaultPrivacyAnnotation(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Annotation.CopyTo(Value);
        }

        STDMETHODIMP
        put_DefaultPrivacyAnnotation(
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Guard(m_Lock);
            return m_Annotation.Duplicate(Value);
        }

        /* IClosable */

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Closable;

            if (m_Closed.exchange(true))
                return S_OK;
            HRESULT Status = m_Filter->QueryInterface(__uuidof(wf::IClosable), Closable.PutVoid());
            if (FAILED(Status))
                return Status;
            return Closable->Close();
        }

        /* IStringable */

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;
            std::wstring Headers;
            rt::String FilterName;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_Filter->GetRuntimeClassName(FilterName.Put());
            if (SUCCEEDED(Status))
                Status = HttpObjectText(m_Defaults.Get(), Headers);
            if (FAILED(Status))
                return Status;
            try
            {
                Text.assign(L"Filter: ");
                Text.append(FilterName.View());
                Text.append(L", DefaultRequestHeaders:\r\n");
                Text.append(Headers);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return ReturnText(Text, Value);
        }

    private:
        /* Fills in what the client adds to every request before it goes out */
        HRESULT
        Prepare(
            _In_ wwh::IHttpRequestMessage *Request)
        {
            rt::ComPtr<wf::IUriRuntimeClass> Uri;
            rt::ComPtr<wwhh::IHttpRequestHeaderCollection> Headers;
            rt::ComPtr<wwh::IHttpRequestMessage2> Annotated;
            std::vector<std::pair<std::wstring, std::wstring>> Defaults;

            HRESULT Status = Request->get_RequestUri(Uri.Put());
            if (FAILED(Status))
                return Status;
            if (!Uri)
                return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);

            Status = Request->get_Headers(Headers.Put());
            if (SUCCEEDED(Status))
                Status = HttpHeaderList(m_Defaults.Get(), Defaults);
            if (FAILED(Status))
                return Status;
            for (const auto &Header : Defaults)
            {
                std::wstring Existing;
                bool Present = false;
                bool Added = false;

                Status = HttpHeaderText(Headers.Get(), Header.first.c_str(), Existing, &Present);
                if (SUCCEEDED(Status) && !Present)
                    Status = HttpHeaderAppendRaw(Headers.Get(), Header.first, Header.second, &Added);
                if (FAILED(Status))
                    return Status;
            }

            std::scoped_lock Guard(m_Lock);
            if (m_Annotation.Empty() ||
                FAILED(Request->QueryInterface(__uuidof(wwh::IHttpRequestMessage2), Annotated.PutVoid())))
            {
                return S_OK;
            }
            rt::String Current;
            Status = Annotated->get_PrivacyAnnotation(Current.Put());
            if (SUCCEEDED(Status) && Current.Empty())
                Status = Annotated->put_PrivacyAnnotation(m_Annotation.Get());
            return Status;
        }

        HRESULT
        NewRequest(
            _In_ PCWSTR Verb,
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _Out_ rt::ComPtr<wwh::IHttpRequestMessage> &Request)
        {
            rt::ComPtr<wwh::IHttpMethod> Method;

            Request.Reset();
            HRESULT Status = HttpStandardMethod(Verb, Method.Put());
            if (SUCCEEDED(Status))
                Status = HttpCreateRequest(Method.Get(), Uri, Request.Put());
            if (SUCCEEDED(Status) && Content)
                Status = Request->put_Content(Content);
            if (SUCCEEDED(Status))
                Status = HttpClaimRequest(Request.Get());
            return Status;
        }

        HRESULT
        Send(
            _In_ wwh::IHttpRequestMessage *Request,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpResponseOperation **Operation)
        {
            HRESULT Status = Prepare(Request);
            if (FAILED(Status))
                return Status;
            if (Option != wwh::HttpCompletionOption_ResponseContentRead)
                return m_Filter->SendRequestAsync(Request, Operation);

            return StartExchange<HttpResponseOperation>(m_Filter.Get(), Request, Finish::Content,
                [](HttpOperation<HttpResponseOperation> *Op, HRESULT Outcome, wwh::IHttpResponseMessage *Response, Payload &)
            {
                if (FAILED(Outcome))
                    Op->Fail(Outcome);
                else
                    Op->Complete(Response);
            }, Operation);
        }

        HRESULT
        SendNew(
            _In_ PCWSTR Verb,
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpResponseOperation **Operation)
        {
            rt::ComPtr<wwh::IHttpRequestMessage> Request;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = NewRequest(Verb, Uri, Content, Request);
            return FAILED(Status) ? Status : Send(Request.Get(), Option, Operation);
        }

        /* A GET whose body is read to the end and handed out as text, a buffer or a stream */
        template <class Interface>
        HRESULT
        Fetch(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_ Finish Mode,
            _In_ std::function<void(HttpOperation<Interface> *, HRESULT, wwh::IHttpResponseMessage *, Payload &)> Deliver,
            _COM_Outptr_ Interface **Operation)
        {
            rt::ComPtr<wwh::IHttpRequestMessage> Request;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = NewRequest(L"GET", Uri, nullptr, Request);
            if (SUCCEEDED(Status))
                Status = Prepare(Request.Get());
            if (FAILED(Status))
                return Status;
            return StartExchange<Interface>(m_Filter.Get(), Request.Get(), Mode, std::move(Deliver), Operation);
        }

        HRESULT
        TrySend(
            _In_ wwh::IHttpRequestMessage *Request,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpRequestResultOperation **Operation)
        {
            rt::ComPtr<wwh::IHttpRequestMessage> Held(Request);

            HRESULT Status = Prepare(Request);
            if (FAILED(Status))
                return Status;

            Finish Mode = Option == wwh::HttpCompletionOption_ResponseContentRead ? Finish::Content : Finish::Headers;
            return StartExchange<HttpRequestResultOperation>(m_Filter.Get(), Request, Mode,
                [Held](HttpOperation<HttpRequestResultOperation> *Op, HRESULT Outcome, wwh::IHttpResponseMessage *Response, Payload &)
            {
                rt::ComPtr<wwh::IHttpRequestResult> Result;
                ResultCore Core;

                Core.Error = Outcome;
                Core.Request = Held;
                Core.Response = Response;
                HRESULT Status = rt::MakeAs<wwh::IHttpRequestResult>(new (std::nothrow) RequestResult(std::move(Core)), Result.Put());
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Result.Get());
            }, Operation);
        }

        HRESULT
        TrySendNew(
            _In_ PCWSTR Verb,
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wwh::IHttpContent *Content,
            _In_ wwh::HttpCompletionOption Option,
            _COM_Outptr_ HttpRequestResultOperation **Operation)
        {
            rt::ComPtr<wwh::IHttpRequestMessage> Request;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = NewRequest(Verb, Uri, Content, Request);
            return FAILED(Status) ? Status : TrySend(Request.Get(), Option, Operation);
        }

        /* The Try form of Fetch: failures end up in the result instead of the operation */
        template <class Interface, class Maker>
        HRESULT
        TryFetch(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_ Finish Mode,
            _In_ Maker Make,
            _COM_Outptr_ Interface **Operation)
        {
            using Result = typename rt::AsyncTraits<Interface>::Result;
            rt::ComPtr<wwh::IHttpRequestMessage> Request;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = NewRequest(L"GET", Uri, nullptr, Request);
            if (SUCCEEDED(Status))
                Status = Prepare(Request.Get());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wwh::IHttpRequestMessage> Held(Request);
            return StartExchange<Interface>(m_Filter.Get(), Request.Get(), Mode,
                [Held, Make](HttpOperation<Interface> *Op, HRESULT Outcome, wwh::IHttpResponseMessage *Response, Payload &Body)
            {
                rt::ComPtr<std::remove_pointer_t<Result>> Made;
                ResultCore Core;

                Core.Error = Outcome;
                Core.Request = Held;
                Core.Response = Response;
                HRESULT Status = Make(std::move(Core), Body, Made.Put());
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Made.Get());
            }, Operation);
        }

        std::mutex m_Lock;
        std::atomic<bool> m_Closed{ false };
        rt::ComPtr<wwhf::IHttpFilter> m_Filter;
        rt::ComPtr<wwhh::IHttpRequestHeaderCollection> m_Defaults;
        rt::String m_Annotation;
    };

    class ClientFactory final : public rt::ActivationFactory<ClientFactory, wwh::IHttpClientFactory>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Web_Http_HttpClient; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            rt::ComPtr<wwhf::IHttpFilter> Filter;
            rt::ComPtr<wwh::IHttpClient> Client;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            HRESULT Status = HttpCreateFilter(Filter.Put());
            if (SUCCEEDED(Status))
                Status = Create(Filter.Get(), Client.Put());
            if (SUCCEEDED(Status))
                *Instance = Client.Detach();
            return Status;
        }

        STDMETHODIMP
        Create(
            _In_ wwhf::IHttpFilter *Filter,
            _COM_Outptr_ wwh::IHttpClient **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Filter)
                return HttpOriginate(E_POINTER, L"filter");

            rt::ComPtr<ClientObject> Client = rt::Make<ClientObject>();
            if (!Client)
                return E_OUTOFMEMORY;
            HRESULT Status = Client->Initialize(Filter);
            if (FAILED(Status))
                return Status;
            return Client->QueryInterface(__uuidof(wwh::IHttpClient), reinterpret_cast<void **>(Value));
        }
    };
}

HRESULT
HttpCreateClientFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<ClientFactory>(Factory);
}
