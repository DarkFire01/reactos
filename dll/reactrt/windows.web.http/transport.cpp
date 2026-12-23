/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WinHTTP transport of the base protocol filter
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

#include <cstdio>

template <>
struct rt::InterfaceName<wf::IAsyncOperation<bool>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

class HttpTransport
{
public:
    ~HttpTransport()
    {
        if (Handle)
            WinHttpCloseHandle(Handle);
    }

    std::mutex Lock;
    HINTERNET Handle = nullptr;
};

namespace
{
    /* Closes a WinHTTP handle when it goes away */
    class InternetHandle
    {
    public:
        InternetHandle() = default;

        InternetHandle(const InternetHandle &) = delete;
        InternetHandle &operator=(const InternetHandle &) = delete;

        InternetHandle(
            _Inout_ InternetHandle &&Other) noexcept : m_Handle(Other.m_Handle)
        {
            Other.m_Handle = nullptr;
        }

        ~InternetHandle()
        {
            Reset();
        }

        HINTERNET
        Get() const
        {
            return m_Handle;
        }

        HINTERNET
        Detach()
        {
            HINTERNET Handle = m_Handle;
            m_Handle = nullptr;
            return Handle;
        }

        void
        Reset(
            _In_opt_ HINTERNET Handle = nullptr)
        {
            if (m_Handle)
                WinHttpCloseHandle(m_Handle);
            m_Handle = Handle;
        }

    private:
        HINTERNET m_Handle = nullptr;
    };

    /* The last WinHTTP error as an HRESULT, with the module's text for it */
    HRESULT
    LastTransportError()
    {
        const DWORD Error = GetLastError();
        const HRESULT Status = Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
        PWSTR Text = nullptr;
        HMODULE Module = GetModuleHandleW(L"winhttp.dll");

        if (Module && FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                                     Module,
                                     Error,
                                     0,
                                     reinterpret_cast<PWSTR>(&Text),
                                     0,
                                     nullptr))
        {
            HttpOriginate(Status, Text);
            LocalFree(Text);
            return Status;
        }
        return HttpOriginate(Status, nullptr);
    }

    /* Writes all bytes, as WinHTTP may take fewer than asked */
    HRESULT
    WriteBytes(
        _In_ HINTERNET Request,
        _In_reads_bytes_(Length) const BYTE *Data,
        _In_ UINT32 Length)
    {
        while (Length)
        {
            DWORD Written = 0;
            if (!WinHttpWriteData(Request, Data, Length, &Written))
                return LastTransportError();
            if (!Written)
                return E_FAIL;
            Data += Written;
            Length -= Written;
        }
        return S_OK;
    }

    /* The body side of a request; chunked requests get their framing here */
    class RequestStream final : public rt::Object<RequestStream, wss::IOutputStream, wf::IClosable>
    {
        using FlushOperation = rt::AsyncOperation<wf::IAsyncOperation<bool>>;

    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IOutputStream"; }

        RequestStream(
            _In_ HINTERNET Request,
            _In_ bool Chunked,
            _In_ std::function<void(UINT64)> Progress) : m_Request(Request), m_Chunked(Chunked), m_Progress(std::move(Progress))
        {
        }

        /* Sends the last chunk of a chunked body */
        HRESULT
        Finish()
        {
            static const char LastChunk[] = "0\r\n\r\n";

            std::scoped_lock Guard(m_Lock);
            if (!m_Request)
                return RO_E_CLOSED;
            if (!m_Chunked)
                return S_OK;
            return WriteBytes(m_Request, reinterpret_cast<const BYTE *>(LastChunk), sizeof(LastChunk) - 1);
        }

        STDMETHODIMP
        WriteAsync(
            _In_ wss::IBuffer *Buffer,
            _COM_Outptr_ StreamWriteOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<StreamWriteOperation>> Op;
            UINT32 Length = 0;
            BYTE *Bytes = nullptr;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Buffer)
                return HttpOriginate(E_POINTER, L"buffer");

            HRESULT Status = Buffer->get_Length(&Length);
            if (SUCCEEDED(Status) && Length)
                Status = HttpBufferBytes(Buffer, &Bytes);
            if (FAILED(Status))
                return Status;

            UINT64 Total = 0;
            {
                std::scoped_lock Guard(m_Lock);
                if (!m_Request)
                    return RO_E_CLOSED;
                if (Length)
                    Status = Send(Bytes, Length);
                if (SUCCEEDED(Status))
                {
                    m_Sent += Length;
                    Total = m_Sent;
                }
            }
            if (SUCCEEDED(Status) && Length && m_Progress)
                m_Progress(Total);

            HRESULT Started = HttpStartOperation(Op, Operation);
            if (FAILED(Started))
                return Started;
            if (FAILED(Status))
                Op->Fail(Status);
            else
                Op->Complete(Length);
            return S_OK;
        }

        STDMETHODIMP
        FlushAsync(
            _COM_Outptr_ IInspectable **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            {
                std::scoped_lock Guard(m_Lock);
                if (!m_Request)
                    return RO_E_CLOSED;
            }

            rt::ComPtr<FlushOperation> Flush = rt::Make<FlushOperation>();
            if (!Flush)
                return E_OUTOFMEMORY;
            Flush->Complete(TRUE);
            return Flush->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Operation));
        }

        STDMETHODIMP
        Close() override
        {
            std::scoped_lock Guard(m_Lock);
            m_Request = nullptr;
            return S_OK;
        }

    private:
        HRESULT
        Send(
            _In_reads_bytes_(Length) const BYTE *Data,
            _In_ UINT32 Length)
        {
            char Frame[16];

            if (!m_Chunked)
                return WriteBytes(m_Request, Data, Length);

            int Size = sprintf_s(Frame, sizeof(Frame), "%X\r\n", Length);
            if (Size <= 0)
                return E_FAIL;
            HRESULT Status = WriteBytes(m_Request, reinterpret_cast<const BYTE *>(Frame), static_cast<UINT32>(Size));
            if (SUCCEEDED(Status))
                Status = WriteBytes(m_Request, Data, Length);
            if (SUCCEEDED(Status))
                Status = WriteBytes(m_Request, reinterpret_cast<const BYTE *>("\r\n"), 2);
            return Status;
        }

        std::mutex m_Lock;
        HINTERNET m_Request;
        bool m_Chunked;
        UINT64 m_Sent = 0;
        std::function<void(UINT64)> m_Progress;
    };

    /* The body of a response, read from the request handle it keeps open */
    class ResponseStream final : public rt::Object<ResponseStream, wss::IInputStream, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IInputStream"; }

        ResponseStream(
            _In_ std::shared_ptr<HttpTransport> Transport,
            _In_ HINTERNET Connect,
            _In_ HINTERNET Request) : m_Transport(std::move(Transport))
        {
            m_Connect.Reset(Connect);
            m_Request.Reset(Request);
        }

        STDMETHODIMP
        ReadAsync(
            _In_ wss::IBuffer *Buffer,
            _In_ UINT32 Count,
            _In_ wss::InputStreamOptions Options,
            _COM_Outptr_ StreamReadOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<StreamReadOperation>> Op;
            UINT32 Capacity = 0;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Buffer)
                return HttpOriginate(E_POINTER, L"buffer");
            HRESULT Status = Buffer->get_Capacity(&Capacity);
            if (FAILED(Status))
                return Status;
            if (Count > Capacity)
                return HttpOriginate(E_INVALIDARG, L"count");
            if (static_cast<UINT32>(Options) > wss::InputStreamOptions_ReadAhead)
                return HttpOriginate(E_INVALIDARG, L"options");
            if (m_Closed)
                return RO_E_CLOSED;
            if (m_Reading.exchange(true))
                return E_ILLEGAL_METHOD_CALL;

            Status = HttpStartOperation(Op, Operation);
            if (SUCCEEDED(Status))
            {
                rt::ComPtr<ResponseStream> Self(this);
                rt::ComPtr<wss::IBuffer> Target(Buffer);
                Status = HttpQueueWork([Self, Target, Count, Options, Op]() { Self->Fill(Target.Get(), Count, Options, Op.Get()); });
                if (FAILED(Status))
                {
                    Op->Fail(Status);
                    (*Operation)->Release();
                    *Operation = nullptr;
                }
            }
            if (FAILED(Status))
                m_Reading = false;
            return Status;
        }

        STDMETHODIMP
        Close() override
        {
            if (m_Closed.exchange(true))
                return S_OK;
            if (m_ReadLock.try_lock())
            {
                DropHandles();
                m_ReadLock.unlock();
            }
            return S_OK;
        }

    private:
        /* Drops the handles; the caller holds the read lock */
        void
        DropHandles()
        {
            m_Request.Reset();
            m_Connect.Reset();
        }

        void
        Fill(
            _In_ wss::IBuffer *Buffer,
            _In_ UINT32 Count,
            _In_ wss::InputStreamOptions Options,
            _In_ HttpOperation<StreamReadOperation> *Op)
        {
            BYTE *Bytes = nullptr;
            UINT32 Filled = 0;
            HRESULT Status = Count ? HttpBufferBytes(Buffer, &Bytes) : S_OK;

            {
                std::scoped_lock Guard(m_ReadLock);
                HINTERNET Request = m_Request.Get();
                UINT32 Wanted = Count;

                if (SUCCEEDED(Status) && !Request)
                    Status = RO_E_CLOSED;
                if (SUCCEEDED(Status) && Wanted && Options == wss::InputStreamOptions_Partial)
                {
                    DWORD Available = 0;
                    if (!WinHttpQueryDataAvailable(Request, &Available))
                        Status = LastTransportError();
                    else if (Available < Wanted)
                        Wanted = Available;
                }
                while (SUCCEEDED(Status) && Filled < Wanted)
                {
                    DWORD Read = 0;
                    if (!WinHttpReadData(Request, Bytes + Filled, Wanted - Filled, &Read))
                    {
                        Status = LastTransportError();
                        break;
                    }
                    if (!Read)
                        break;
                    Filled += Read;
                }
                if (m_Closed)
                    DropHandles();
            }
            m_Reading = false;

            if (SUCCEEDED(Status))
                Status = Buffer->put_Length(Filled);
            if (FAILED(Status))
                Op->Fail(Status);
            else
                Op->Complete(Buffer);
        }

        std::shared_ptr<HttpTransport> m_Transport;
        std::mutex m_ReadLock;
        InternetHandle m_Connect;
        InternetHandle m_Request;
        std::atomic<bool> m_Closed{ false };
        std::atomic<bool> m_Reading{ false };
    };

    /* One trip of a request through WinHTTP, from the request message to the response message */
    class Exchange
    {
    public:
        Exchange(
            _In_ std::shared_ptr<HttpTransport> Transport,
            _In_ HttpFilterSettings Settings,
            _In_ rt::ComPtr<wwh::IHttpRequestMessage> Request,
            _In_ rt::ComPtr<HttpOperation<HttpResponseOperation>> Op)
            : m_Transport(std::move(Transport)), m_Settings(std::move(Settings)), m_Request(std::move(Request)), m_Op(std::move(Op))
        {
        }

        HRESULT
        Run(
            _COM_Outptr_ wwh::IHttpResponseMessage **Response)
        {
            *Response = nullptr;
            HRESULT Status = ReadRequest();
            if (SUCCEEDED(Status))
                Status = SettleLength();
            if (SUCCEEDED(Status))
                Status = CollectHeaders();
            if (SUCCEEDED(Status))
                Status = OpenHandles();
            if (SUCCEEDED(Status))
                Status = Configure();
            if (SUCCEEDED(Status))
                Status = Transmit();
            if (SUCCEEDED(Status))
                Status = Receive();
            if (SUCCEEDED(Status))
                Status = BuildResponse(Response);
            return Status;
        }

    private:
        bool
        Canceled()
        {
            return !m_Op->Running();
        }

        void
        Report(
            _In_ wwh::HttpProgressStage Stage)
        {
            wwh::HttpProgress Progress{};

            Progress.Stage = Stage;
            Progress.BytesSent = m_BytesSent;
            Progress.TotalBytesToSend = m_TotalToSend.Get();
            m_Op->ReportProgress(Progress);
        }

        HRESULT
        ReadRequest()
        {
            rt::ComPtr<wf::IUriRuntimeClass> Uri;
            rt::ComPtr<wwh::IHttpMethod> Method;
            rt::String Verb;

            HRESULT Status = m_Request->get_RequestUri(Uri.Put());
            if (FAILED(Status))
                return Status;
            if (!Uri)
                return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);
            Status = HttpUriText(Uri.Get(), m_Url);
            if (FAILED(Status))
                return Status;

            Status = m_Request->get_Method(Method.Put());
            if (SUCCEEDED(Status) && Method)
                Status = Method->get_Method(Verb.Put());
            if (FAILED(Status))
                return Status;
            m_Verb.assign(Verb.Empty() ? std::wstring_view(L"GET") : Verb.View());

            Status = m_Request->get_Headers(m_RequestHeaders.Put());
            if (FAILED(Status))
                return Status;
            Status = m_Request->get_Content(m_Content.Put());
            if (SUCCEEDED(Status) && m_Content)
                Status = m_Content->get_Headers(m_ContentHeaders.Put());
            return Status;
        }

        bool
        HasChunkedCoding()
        {
            std::wstring Codings;
            bool Present = false;

            if (FAILED(HttpHeaderText(m_RequestHeaders.Get(), L"Transfer-Encoding", Codings, &Present)) || !Present)
                return false;

            std::wstring_view Rest(Codings);
            while (!Rest.empty())
            {
                size_t Comma = Rest.find(L',');
                std::wstring_view Item = HttpTrim(Rest.substr(0, Comma));
                if (HttpEqualsNoCase(Item, L"chunked"))
                    return true;
                if (Comma == std::wstring_view::npos)
                    break;
                Rest.remove_prefix(Comma + 1);
            }
            return false;
        }

        /* Gives the body a Content-Length or makes the request chunked when its size is unknown */
        HRESULT
        SettleLength()
        {
            rt::ComPtr<wf::IReference<UINT64>> Declared;
            UINT64 Length = 0;

            m_Chunked = HasChunkedCoding();
            if (!m_Content || !m_ContentHeaders)
                return m_Chunked ? HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr) : S_OK;

            HRESULT Status = m_ContentHeaders->get_ContentLength(Declared.Put());
            if (FAILED(Status))
                return Status;
            if (Declared)
            {
                if (m_Chunked)
                    return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);
                Status = Declared->get_Value(&Length);
                if (FAILED(Status))
                    return Status;
                if (Length > UINT32_MAX)
                    return HttpOriginate(E_INVALIDARG, nullptr);
                m_Length = static_cast<UINT32>(Length);
                return HttpBoxUInt64(Length, m_TotalToSend.Put());
            }
            if (m_Chunked)
                return S_OK;

            boolean Known = FALSE;
            Status = m_Content->TryComputeLength(&Length, &Known);
            if (FAILED(Status))
                return Status;
            if (Known && Length <= UINT32_MAX)
            {
                Status = HttpBoxUInt64(Length, m_TotalToSend.Put());
                if (SUCCEEDED(Status))
                    Status = m_ContentHeaders->put_ContentLength(m_TotalToSend.Get());
                if (SUCCEEDED(Status))
                    m_Length = static_cast<UINT32>(Length);
                return Status;
            }

            bool Added = false;
            Status = HttpHeaderAppendRaw(m_RequestHeaders.Get(), L"Transfer-Encoding", L"chunked", &Added);
            if (SUCCEEDED(Status))
                m_Chunked = true;
            return Status;
        }

        HRESULT
        AppendHeaders(
            _In_ IUnknown *Collection)
        {
            std::vector<std::pair<std::wstring, std::wstring>> Headers;

            HRESULT Status = HttpHeaderList(Collection, Headers);
            if (FAILED(Status))
                return Status;
            try
            {
                for (const auto &Header : Headers)
                {
                    if (Header.first.find(L'\0') != std::wstring::npos || Header.second.find(L'\0') != std::wstring::npos)
                        return E_INVALIDARG;
                    m_HeaderBlock.append(Header.first);
                    m_HeaderBlock.append(L": ");
                    m_HeaderBlock.append(Header.second);
                    m_HeaderBlock.append(L"\r\n");
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        HRESULT
        CollectHeaders()
        {
            HRESULT Status = AppendHeaders(m_RequestHeaders.Get());
            if (SUCCEEDED(Status) && m_ContentHeaders)
                Status = AppendHeaders(m_ContentHeaders.Get());
            return Status;
        }

        HRESULT
        OpenHandles()
        {
            URL_COMPONENTS Parts;
            std::wstring Host;
            std::wstring Path;

            ZeroMemory(&Parts, sizeof(Parts));
            Parts.dwStructSize = sizeof(Parts);
            Parts.dwHostNameLength = static_cast<DWORD>(-1);
            Parts.dwUrlPathLength = static_cast<DWORD>(-1);
            Parts.dwExtraInfoLength = static_cast<DWORD>(-1);
            if (!WinHttpCrackUrl(m_Url.c_str(), static_cast<DWORD>(m_Url.size()), 0, &Parts))
                return LastTransportError();
            try
            {
                Host.assign(Parts.lpszHostName, Parts.dwHostNameLength);
                if (Parts.lpszUrlPath)
                    Path.assign(Parts.lpszUrlPath, Parts.dwUrlPathLength);
                if (Parts.lpszExtraInfo)
                    Path.append(Parts.lpszExtraInfo, Parts.dwExtraInfoLength);
                if (Path.empty())
                    Path.assign(L"/");
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            {
                std::scoped_lock Guard(m_Transport->Lock);
                if (!m_Transport->Handle)
                    return RO_E_CLOSED;
                DWORD Connections = m_Settings.MaxConnectionsPerServer;
                WinHttpSetOption(m_Transport->Handle, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &Connections, sizeof(Connections));
                m_Connect.Reset(WinHttpConnect(m_Transport->Handle, Host.c_str(), Parts.nPort, 0));
                if (!m_Connect.Get())
                    return LastTransportError();
            }

            DWORD Flags = Parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
            m_Handle.Reset(WinHttpOpenRequest(m_Connect.Get(),
                                              m_Verb.c_str(),
                                              Path.c_str(),
                                              nullptr,
                                              WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              Flags));
            if (!m_Handle.Get())
                return LastTransportError();
            return S_OK;
        }

        HRESULT
        SetOption(
            _In_ DWORD Option,
            _In_ DWORD Value)
        {
            if (!WinHttpSetOption(m_Handle.Get(), Option, &Value, sizeof(Value)))
                return LastTransportError();
            return S_OK;
        }

        HRESULT
        Configure()
        {
            DWORD Ignore = 0;
            HRESULT Status = S_OK;

            if (!m_Settings.AllowAutoRedirect)
                Status = SetOption(WINHTTP_OPTION_REDIRECT_POLICY, WINHTTP_OPTION_REDIRECT_POLICY_NEVER);
            if (SUCCEEDED(Status) && m_Settings.NoCookies)
                Status = SetOption(WINHTTP_OPTION_DISABLE_FEATURE, WINHTTP_DISABLE_COOKIES);
            if (FAILED(Status))
                return Status;

            for (wscc::ChainValidationResult Error : m_Settings.IgnorableErrors)
            {
                switch (Error)
                {
                    case wscc::ChainValidationResult_Untrusted:
                    case wscc::ChainValidationResult_IncompleteChain:
                        Ignore |= SECURITY_FLAG_IGNORE_UNKNOWN_CA;
                        break;
                    case wscc::ChainValidationResult_Expired:
                        Ignore |= SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
                        break;
                    case wscc::ChainValidationResult_InvalidName:
                        Ignore |= SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
                        break;
                    case wscc::ChainValidationResult_WrongUsage:
                        Ignore |= SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
                        break;
                    default:
                        break;
                }
            }
            if (Ignore)
                Status = SetOption(WINHTTP_OPTION_SECURITY_FLAGS, Ignore);
            return Status;
        }

        HRESULT
        Transmit()
        {
            if (Canceled())
                return E_ABORT;

            Report(wwh::HttpProgressStage_SendingHeaders);
            if (!m_HeaderBlock.empty() &&
                !WinHttpAddRequestHeaders(m_Handle.Get(),
                                          m_HeaderBlock.c_str(),
                                          static_cast<DWORD>(m_HeaderBlock.size()),
                                          WINHTTP_ADDREQ_FLAG_ADD))
            {
                return LastTransportError();
            }

            DWORD Total = m_Chunked ? WINHTTP_IGNORE_REQUEST_TOTAL_LENGTH : m_Length;
            if (!WinHttpSendRequest(m_Handle.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, Total, 0))
                return LastTransportError();
            if (!m_Content)
                return S_OK;

            Report(wwh::HttpProgressStage_SendingContent);
            rt::ComPtr<RequestStream> Body = rt::Make<RequestStream>(m_Handle.Get(), m_Chunked, [this](UINT64 Sent)
            {
                m_BytesSent = Sent;
                Report(wwh::HttpProgressStage_SendingContent);
            });
            if (!Body)
                return E_OUTOFMEMORY;

            rt::ComPtr<ContentLengthOperation> Upload;
            UINT64 Written = 0;
            HRESULT Status = m_Content->WriteToStreamAsync(Body.Get(), Upload.Put());
            if (SUCCEEDED(Status))
                Status = HttpAwait(Upload.Get(), &Written);
            if (SUCCEEDED(Status))
                Status = Body->Finish();
            Body->Close();
            return Status;
        }

        HRESULT
        Receive()
        {
            if (Canceled())
                return E_ABORT;
            Report(wwh::HttpProgressStage_WaitingForResponse);
            if (!WinHttpReceiveResponse(m_Handle.Get(), nullptr))
                return LastTransportError();
            if (Canceled())
                return E_ABORT;
            Report(wwh::HttpProgressStage_ReceivingHeaders);
            return S_OK;
        }

        /* Reads a header or option that WinHTTP hands out as text; empty when it has none */
        std::wstring
        QueryText(
            _In_ DWORD Info)
        {
            DWORD Size = 0;
            std::wstring Text;

            WinHttpQueryHeaders(m_Handle.Get(), Info, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &Size, WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !Size)
                return Text;
            try
            {
                Text.resize(Size / sizeof(WCHAR) + 1);
            }
            catch (...)
            {
                return std::wstring();
            }
            if (!WinHttpQueryHeaders(m_Handle.Get(), Info, WINHTTP_HEADER_NAME_BY_INDEX, &Text[0], &Size, WINHTTP_NO_HEADER_INDEX))
                return std::wstring();
            Text.resize(Size / sizeof(WCHAR));
            return Text;
        }

        std::wstring
        FinalUrl()
        {
            DWORD Size = 0;
            std::wstring Text;

            WinHttpQueryOption(m_Handle.Get(), WINHTTP_OPTION_URL, nullptr, &Size);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !Size)
                return Text;
            try
            {
                Text.resize(Size / sizeof(WCHAR) + 1);
            }
            catch (...)
            {
                return std::wstring();
            }
            if (!WinHttpQueryOption(m_Handle.Get(), WINHTTP_OPTION_URL, &Text[0], &Size))
                return std::wstring();
            Text.resize(wcsnlen(Text.c_str(), Size / sizeof(WCHAR)));
            return Text;
        }

        HRESULT
        PutVersion(
            _In_ wwh::IHttpResponseMessage *Response)
        {
            std::wstring Version = QueryText(WINHTTP_QUERY_VERSION);

            if (HttpEqualsNoCase(Version, L"HTTP/1.0"))
                return Response->put_Version(wwh::HttpVersion_Http10);
            if (HttpEqualsNoCase(Version, L"HTTP/1.1"))
                return Response->put_Version(wwh::HttpVersion_Http11);
            if (HttpEqualsNoCase(Version, L"HTTP/2") || HttpEqualsNoCase(Version, L"HTTP/2.0"))
                return Response->put_Version(wwh::HttpVersion_Http20);
            return S_OK;
        }

        /* Response headers go to the content when they describe the body */
        static HRESULT
        SortHeaders(
            _In_ std::wstring_view Raw,
            _In_ IUnknown *Headers,
            _In_ IUnknown *ContentHeaders)
        {
            std::wstring_view Rest(Raw);
            bool StatusLine = true;

            while (!Rest.empty())
            {
                size_t End = Rest.find(L"\r\n");
                std::wstring_view Line = Rest.substr(0, End);
                Rest.remove_prefix(End == std::wstring_view::npos ? Rest.size() : End + 2);
                if (StatusLine)
                {
                    StatusLine = false;
                    continue;
                }

                size_t Colon = Line.find(L':');
                if (Colon == std::wstring_view::npos)
                    continue;
                std::wstring_view Name = HttpTrim(Line.substr(0, Colon));
                std::wstring_view Value = HttpTrim(Line.substr(Colon + 1));
                if (Name.empty())
                    continue;

                bool Added = false;
                HRESULT Status = HttpHeaderAppendRaw(HttpIsContentHeader(Name) ? ContentHeaders : Headers, Name, Value, &Added);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        HRESULT
        BuildResponse(
            _COM_Outptr_ wwh::IHttpResponseMessage **Out)
        {
            rt::ComPtr<wwh::IHttpResponseMessage> Response;
            rt::ComPtr<wwh::IHttpContent> Content;
            rt::ComPtr<wwhh::IHttpResponseHeaderCollection> Headers;
            rt::ComPtr<wwhh::IHttpContentHeaderCollection> ContentHeaders;
            rt::String Reason;
            DWORD Code = 0;
            DWORD Size = sizeof(Code);

            *Out = nullptr;
            if (!WinHttpQueryHeaders(m_Handle.Get(),
                                     WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                     WINHTTP_HEADER_NAME_BY_INDEX,
                                     &Code,
                                     &Size,
                                     WINHTTP_NO_HEADER_INDEX))
            {
                return LastTransportError();
            }

            HRESULT Status = HttpCreateResponse(static_cast<wwh::HttpStatusCode>(Code), Response.Put());
            if (FAILED(Status))
                return Status;

            std::wstring Final = FinalUrl();
            if (!Final.empty() && Final != m_Url)
            {
                rt::ComPtr<wf::IUriRuntimeClass> Moved;
                Status = HttpCreateUri(Final, Moved.Put());
                if (SUCCEEDED(Status))
                    Status = m_Request->put_RequestUri(Moved.Get());
                if (FAILED(Status))
                    return Status;
            }

            Status = Response->put_RequestMessage(m_Request.Get());
            if (SUCCEEDED(Status))
                Status = Reason.Set(QueryText(WINHTTP_QUERY_STATUS_TEXT));
            if (SUCCEEDED(Status))
                Status = Response->put_ReasonPhrase(Reason.Get());
            if (SUCCEEDED(Status))
                Status = PutVersion(Response.Get());
            if (SUCCEEDED(Status))
                Status = Response->put_Source(wwh::HttpResponseMessageSource_Network);
            if (FAILED(Status))
                return Status;

            /* The stream takes the handles, so the headers are read out first */
            std::wstring Raw = QueryText(WINHTTP_QUERY_RAW_HEADERS_CRLF);
            rt::ComPtr<ResponseStream> Body = rt::Make<ResponseStream>(m_Transport, m_Connect.Get(), m_Handle.Get());
            if (!Body)
                return E_OUTOFMEMORY;
            m_Connect.Detach();
            m_Handle.Detach();
            Status = HttpCreateStreamContent(Body.Get(), Content.Put());
            if (SUCCEEDED(Status))
                Status = Response->put_Content(Content.Get());
            if (SUCCEEDED(Status))
                Status = Content->get_Headers(ContentHeaders.Put());
            if (SUCCEEDED(Status))
                Status = Response->get_Headers(Headers.Put());
            if (FAILED(Status))
                return Status;

            Status = SortHeaders(Raw, Headers.Get(), ContentHeaders.Get());
            if (FAILED(Status))
                return Status;
            *Out = Response.Detach();
            return S_OK;
        }

        std::shared_ptr<HttpTransport> m_Transport;
        HttpFilterSettings m_Settings;
        rt::ComPtr<wwh::IHttpRequestMessage> m_Request;
        rt::ComPtr<HttpOperation<HttpResponseOperation>> m_Op;
        rt::ComPtr<wwhh::IHttpRequestHeaderCollection> m_RequestHeaders;
        rt::ComPtr<wwh::IHttpContent> m_Content;
        rt::ComPtr<wwhh::IHttpContentHeaderCollection> m_ContentHeaders;
        rt::ComPtr<wf::IReference<UINT64>> m_TotalToSend;
        std::wstring m_Url;
        std::wstring m_Verb;
        std::wstring m_HeaderBlock;
        InternetHandle m_Connect;
        InternetHandle m_Handle;
        UINT32 m_Length = 0;
        UINT64 m_BytesSent = 0;
        bool m_Chunked = false;
    };
}

HRESULT
HttpOpenTransport(
    _In_ bool UseProxy,
    _Out_ std::shared_ptr<HttpTransport> &Session)
{
    Session.reset();
    try
    {
        Session = std::make_shared<HttpTransport>();
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    DWORD Access = UseProxy ? WINHTTP_ACCESS_TYPE_DEFAULT_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
    Session->Handle = WinHttpOpen(nullptr, Access, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!Session->Handle)
    {
        Session.reset();
        return LastTransportError();
    }
    return S_OK;
}

void
HttpCloseTransport(
    _In_ HttpTransport &Session)
{
    HINTERNET Handle;

    {
        std::scoped_lock Guard(Session.Lock);
        Handle = Session.Handle;
        Session.Handle = nullptr;
    }
    if (Handle)
        WinHttpCloseHandle(Handle);
}

void
HttpSendRequest(
    _In_ std::shared_ptr<HttpTransport> Session,
    _In_ HttpFilterSettings Settings,
    _In_ rt::ComPtr<wwh::IHttpRequestMessage> Request,
    _In_ rt::ComPtr<HttpOperation<HttpResponseOperation>> Op)
{
    rt::ComPtr<wwh::IHttpResponseMessage> Response;
    Exchange Trip(std::move(Session), std::move(Settings), std::move(Request), Op);

    if (!Op->Running())
        return;
    HRESULT Status = Trip.Run(Response.Put());
    if (FAILED(Status))
        Op->Fail(Status);
    else
        Op->Complete(Response.Get());
}
