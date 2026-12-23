/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     String, buffer and stream contents
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

namespace
{
    struct ByteOrderMark
    {
        PCWSTR Charset;
        UINT32 Length;
        BYTE Bytes[4];
    };

    constexpr ByteOrderMark ByteOrderMarks[] = {
        { L"UTF-8", 3, { 0xEF, 0xBB, 0xBF } },
        { L"UTF-16LE", 2, { 0xFF, 0xFE } },
        { L"UTF-16BE", 2, { 0xFE, 0xFF } },
        { L"GB18030", 4, { 0x84, 0x31, 0x95, 0x33 } },
    };

    struct CharsetName
    {
        PCWSTR Name;
        UINT CodePage;
    };

    constexpr CharsetName CharsetNames[] = {
        { L"utf-8", CP_UTF8 },           { L"utf8", CP_UTF8 },
        { L"utf-16", 1200 },             { L"utf-16le", 1200 },
        { L"unicode", 1200 },            { L"utf-16be", 1201 },
        { L"unicodefffe", 1201 },        { L"iso-8859-1", 28591 },
        { L"latin1", 28591 },            { L"l1", 28591 },
        { L"us-ascii", 20127 },          { L"ascii", 20127 },
        { L"iso-8859-2", 28592 },        { L"iso-8859-5", 28595 },
        { L"iso-8859-7", 28597 },        { L"iso-8859-9", 28599 },
        { L"iso-8859-15", 28605 },       { L"windows-1250", 1250 },
        { L"windows-1251", 1251 },       { L"windows-1252", 1252 },
        { L"windows-1253", 1253 },       { L"windows-1254", 1254 },
        { L"windows-1255", 1255 },       { L"windows-1256", 1256 },
        { L"windows-1257", 1257 },       { L"windows-1258", 1258 },
        { L"koi8-r", 20866 },            { L"koi8-u", 21866 },
        { L"shift_jis", 932 },           { L"euc-jp", 20932 },
        { L"iso-2022-jp", 50220 },       { L"gb2312", 936 },
        { L"gbk", 936 },                 { L"gb18030", 54936 },
        { L"big5", 950 },                { L"euc-kr", 51949 },
        { L"ks_c_5601-1987", 949 },      { L"utf-7", CP_UTF7 },
    };

    /* Code pages that must decode cleanly; every other one replaces what it cannot map */
    bool
    IsStrictCodePage(
        _In_ UINT CodePage)
    {
        switch (CodePage)
        {
            case 1250:
            case 1251:
            case 1252:
            case 1253:
            case 1254:
            case 1257:
            case 28591:
            case CP_UTF8:
                return true;
        }
        return false;
    }

    bool
    FindCodePage(
        _In_ std::wstring_view Charset,
        _Out_ UINT *CodePage)
    {
        *CodePage = 0;
        Charset = HttpTrim(Charset);
        if (Charset.size() >= 2 && Charset.front() == L'"' && Charset.back() == L'"')
            Charset = Charset.substr(1, Charset.size() - 2);
        for (const CharsetName &Entry : CharsetNames)
        {
            if (HttpEqualsNoCase(Entry.Name, Charset))
            {
                *CodePage = Entry.CodePage;
                return true;
            }
        }
        return false;
    }

    PCWSTR
    CharsetFromMark(
        _In_reads_bytes_(Length) const BYTE *Data,
        _In_ UINT32 Length)
    {
        for (const ByteOrderMark &Mark : ByteOrderMarks)
        {
            if (Length >= Mark.Length && memcmp(Data, Mark.Bytes, Mark.Length) == 0)
                return Mark.Charset;
        }
        return nullptr;
    }

    bool
    IsJsonMediaType(
        _In_ std::wstring_view MediaType)
    {
        static constexpr std::wstring_view Suffix = L"+json";

        if (HttpEqualsNoCase(MediaType, L"application/json"))
            return true;
        return MediaType.size() > Suffix.size() && HttpEqualsNoCase(MediaType.substr(MediaType.size() - Suffix.size()), Suffix);
    }

    /* The charset the headers name, then a byte order mark, then UTF-8 for JSON and Latin-1 for the rest */
    std::wstring
    PickCharset(
        _In_ wwhh::IHttpContentHeaderCollection *Headers,
        _In_reads_bytes_(Length) const BYTE *Data,
        _In_ UINT32 Length)
    {
        rt::ComPtr<wwhh::IHttpMediaTypeHeaderValue> ContentType;
        rt::String Charset;
        rt::String MediaType;

        Headers->get_ContentType(ContentType.Put());
        if (ContentType && SUCCEEDED(ContentType->get_CharSet(Charset.Put())) && !Charset.Empty())
            return std::wstring(Charset.View());

        PCWSTR Marked = CharsetFromMark(Data, Length);
        if (Marked)
            return Marked;

        if (ContentType && SUCCEEDED(ContentType->get_MediaType(MediaType.Put())) && IsJsonMediaType(MediaType.View()))
            return L"UTF-8";
        return L"ISO-8859-1";
    }

    HRESULT
    DecodeText(
        _In_ std::wstring_view Charset,
        _In_reads_bytes_(Length) const BYTE *Data,
        _In_ UINT32 Length,
        _Out_ HSTRING *Text)
    {
        UINT CodePage;

        *Text = nullptr;
        if (!FindCodePage(Charset, &CodePage))
            return E_INVALIDARG;

        for (const ByteOrderMark &Mark : ByteOrderMarks)
        {
            if (!HttpEqualsNoCase(Mark.Charset, Charset))
                continue;
            if (Length >= Mark.Length && memcmp(Data, Mark.Bytes, Mark.Length) == 0)
            {
                Data += Mark.Length;
                Length -= Mark.Length;
            }
            break;
        }
        if (!Length)
            return S_OK;

        if (CodePage == 1200 || CodePage == 1201)
        {
            if (Length & 1)
                return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
            std::wstring Wide(Length / 2, L'\0');
            for (UINT32 Index = 0; Index < Length / 2; Index++)
            {
                const BYTE Low = Data[Index * 2 + (CodePage == 1200 ? 0 : 1)];
                const BYTE High = Data[Index * 2 + (CodePage == 1200 ? 1 : 0)];
                Wide[Index] = static_cast<wchar_t>(Low | (High << 8));
            }
            return rt::MakeString(Wide, Text);
        }

        if (Length > INT32_MAX)
            return E_OUTOFMEMORY;
        const DWORD Flags = IsStrictCodePage(CodePage) ? MB_ERR_INVALID_CHARS : 0;
        const int Needed = MultiByteToWideChar(CodePage, Flags, reinterpret_cast<LPCCH>(Data), static_cast<int>(Length), nullptr, 0);
        if (Needed <= 0)
            return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
        std::wstring Wide(Needed, L'\0');
        MultiByteToWideChar(CodePage, Flags, reinterpret_cast<LPCCH>(Data), static_cast<int>(Length), Wide.data(), Needed);
        return rt::MakeString(Wide, Text);
    }

    HRESULT
    EncodeText(
        _In_ std::wstring_view Text,
        _In_ wss::UnicodeEncoding Encoding,
        _Out_ std::vector<BYTE> &Bytes)
    {
        Bytes.clear();
        if (Text.empty())
            return S_OK;

        try
        {
            if (Encoding == wss::UnicodeEncoding_Utf8)
            {
                const int Needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Text.data(), static_cast<int>(Text.size()), nullptr, 0, nullptr, nullptr);
                if (Needed <= 0)
                    return HRESULT_FROM_WIN32(GetLastError());
                Bytes.resize(Needed);
                WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Text.data(), static_cast<int>(Text.size()), reinterpret_cast<LPSTR>(Bytes.data()), Needed,
                                    nullptr, nullptr);
                return S_OK;
            }

            Bytes.resize(Text.size() * 2);
            for (size_t Index = 0; Index < Text.size(); Index++)
            {
                const BYTE Low = static_cast<BYTE>(Text[Index] & 0xFF);
                const BYTE High = static_cast<BYTE>(Text[Index] >> 8);
                Bytes[Index * 2] = Encoding == wss::UnicodeEncoding_Utf16LE ? Low : High;
                Bytes[Index * 2 + 1] = Encoding == wss::UnicodeEncoding_Utf16LE ? High : Low;
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    /* Reads a stream to its end on the calling worker thread */
    HRESULT
    ReadToEnd(
        _In_ wss::IInputStream *Stream,
        _In_ const std::function<void(UINT64)> &Progress,
        _Out_ std::vector<BYTE> &Bytes)
    {
        Bytes.clear();
        while (true)
        {
            rt::ComPtr<wss::IBuffer> Chunk;
            rt::ComPtr<StreamReadOperation> Read;
            rt::ComPtr<wss::IBuffer> Filled;
            UINT32 Length = 0;
            BYTE *Data;

            HRESULT Status = HttpCreateBuffer(HttpReadChunk, Chunk.Put());
            if (SUCCEEDED(Status))
                Status = Stream->ReadAsync(Chunk.Get(), HttpReadChunk, wss::InputStreamOptions_Partial, Read.Put());
            if (SUCCEEDED(Status))
                Status = HttpAwait(Read.Get(), Filled.Put());
            if (SUCCEEDED(Status) && Filled)
                Status = Filled->get_Length(&Length);
            if (FAILED(Status))
                return Status;
            if (!Length)
                return S_OK;
            if (Bytes.size() + Length > UINT32_MAX)
                return E_OUTOFMEMORY;
            Status = HttpBufferBytes(Filled.Get(), &Data);
            if (FAILED(Status))
                return Status;
            try
            {
                Bytes.insert(Bytes.end(), Data, Data + Length);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (Progress)
                Progress(Bytes.size());
        }
    }

    HRESULT
    WriteAll(
        _In_ wss::IOutputStream *Output,
        _In_ wss::IBuffer *Buffer,
        _Out_ UINT32 *Written)
    {
        rt::ComPtr<StreamWriteOperation> Write;

        *Written = 0;
        HRESULT Status = Output->WriteAsync(Buffer, Write.Put());
        if (FAILED(Status))
            return Status;
        return HttpAwait(Write.Get(), Written);
    }

    HRESULT
    CopyStream(
        _In_ wss::IInputStream *Input,
        _In_ wss::IOutputStream *Output,
        _In_ const std::function<void(UINT64)> &Progress,
        _Out_ UINT64 *Total)
    {
        *Total = 0;
        while (true)
        {
            rt::ComPtr<wss::IBuffer> Chunk;
            rt::ComPtr<StreamReadOperation> Read;
            rt::ComPtr<wss::IBuffer> Filled;
            UINT32 Length = 0;
            UINT32 Written;

            HRESULT Status = HttpCreateBuffer(HttpReadChunk, Chunk.Put());
            if (SUCCEEDED(Status))
                Status = Input->ReadAsync(Chunk.Get(), HttpReadChunk, wss::InputStreamOptions_Partial, Read.Put());
            if (SUCCEEDED(Status))
                Status = HttpAwait(Read.Get(), Filled.Put());
            if (SUCCEEDED(Status) && Filled)
                Status = Filled->get_Length(&Length);
            if (FAILED(Status))
                return Status;
            if (!Length)
                return S_OK;
            Status = WriteAll(Output, Filled.Get(), &Written);
            if (FAILED(Status))
                return Status;
            *Total += Written;
            if (Progress)
                Progress(*Total);
        }
    }

    /* Read-only view of a byte range of a buffer, handed out by ReadAsInputStreamAsync */
    class BufferedInputStream final : public rt::Object<BufferedInputStream, wss::IInputStream, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IInputStream"; }

        BufferedInputStream(
            _In_ wss::IBuffer *Buffer,
            _In_ UINT32 Offset,
            _In_ UINT32 Count) : m_Buffer(Buffer), m_Offset(Offset), m_Remaining(Count)
        {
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
            BYTE *Target;
            BYTE *Source;

            UNREFERENCED_PARAMETER(Options);
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Buffer)
                return HttpOriginate(E_POINTER, L"buffer");
            if (!Count)
                return HttpOriginate(E_INVALIDARG, L"count");
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = Buffer->get_Capacity(&Capacity);
            if (FAILED(Status))
                return Status;
            if (Count > Capacity)
                return HttpOriginate(E_INVALIDARG, L"count");
            Status = HttpBufferBytes(Buffer, &Target);
            if (FAILED(Status))
                return Status;
            Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;

            UINT32 Copied = 0;
            {
                std::scoped_lock Guard(m_Lock);
                Status = HttpBufferBytes(m_Buffer.Get(), &Source);
                if (SUCCEEDED(Status))
                {
                    Copied = Count < m_Remaining ? Count : m_Remaining;
                    if (Copied)
                        CopyMemory(Target, Source + m_Offset, Copied);
                    m_Offset += Copied;
                    m_Remaining -= Copied;
                }
            }
            if (SUCCEEDED(Status))
                Status = Buffer->put_Length(Copied);
            if (FAILED(Status))
                Op->Fail(Status);
            else
                Op->Complete(Buffer);
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            m_Closed = true;
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<wss::IBuffer> m_Buffer;
        UINT32 m_Offset;
        UINT32 m_Remaining;
        std::atomic<bool> m_Closed{ false };
    };

    enum class ContentKind
    {
        String,
        Buffer,
        Stream
    };

    /*
     * One class for the three contents. A content is buffered when it holds a byte range of a buffer;
     * stream contents become buffered the first time something reads them whole.
     */
    class ContentObject final : public rt::Object<ContentObject, wwh::IHttpContent, wf::IClosable, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpStreamContent"; }

        explicit ContentObject(
            _In_ ContentKind Kind) : m_Kind(Kind)
        {
        }

        STDMETHODIMP
        GetRuntimeClassName(
            _Out_ HSTRING *Name) override
        {
            if (!Name)
                return E_POINTER;
            switch (m_Kind)
            {
                case ContentKind::String:
                    return rt::MakeString(L"Windows.Web.Http.HttpStringContent", Name);
                case ContentKind::Buffer:
                    return rt::MakeString(L"Windows.Web.Http.HttpBufferContent", Name);
                default:
                    return rt::MakeString(L"Windows.Web.Http.HttpStreamContent", Name);
            }
        }

        HRESULT
        InitializeHeaders()
        {
            rt::ComPtr<IInspectable> Collection;

            HRESULT Status = HttpCreateHeaderCollection(HeaderOwner::Content, Collection.Put());
            if (FAILED(Status))
                return Status;
            return Collection->QueryInterface(__uuidof(wwhh::IHttpContentHeaderCollection), m_Headers.PutVoid());
        }

        HRESULT
        SetLength(
            _In_ UINT64 Length)
        {
            rt::ComPtr<wf::IReference<UINT64>> Box;

            HRESULT Status = HttpBoxUInt64(Length, Box.Put());
            if (FAILED(Status))
                return Status;
            return m_Headers->put_ContentLength(Box.Get());
        }

        HRESULT
        InitializeFromBytes(
            _In_ const std::vector<BYTE> &Bytes)
        {
            rt::ComPtr<wss::IBuffer> Buffer;

            HRESULT Status = HttpCopyToBuffer(Bytes.data(), static_cast<UINT32>(Bytes.size()), Buffer.Put());
            if (FAILED(Status))
                return Status;
            m_Buffer = Buffer;
            m_Offset = 0;
            m_Count = static_cast<UINT32>(Bytes.size());
            Status = InitializeHeaders();
            if (SUCCEEDED(Status))
                Status = SetLength(m_Count);
            return Status;
        }

        HRESULT
        InitializeFromBuffer(
            _In_ wss::IBuffer *Buffer,
            _In_ UINT32 Offset,
            _In_ UINT32 Count)
        {
            m_Buffer = Buffer;
            m_Offset = Offset;
            m_Count = Count;
            HRESULT Status = InitializeHeaders();
            if (SUCCEEDED(Status))
                Status = SetLength(Count);
            return Status;
        }

        /* A random access stream remembers where it was, so a second send can start over */
        HRESULT
        InitializeFromStream(
            _In_ wss::IInputStream *Stream)
        {
            HRESULT Status = InitializeHeaders();
            if (FAILED(Status))
                return Status;
            m_Stream = Stream;
            if (SUCCEEDED(Stream->QueryInterface(__uuidof(wss::IRandomAccessStream), m_RandomAccess.PutVoid())))
            {
                Status = m_RandomAccess->get_Position(&m_StartPosition);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        wwhh::IHttpContentHeaderCollection *Headers() { return m_Headers.Get(); }

        STDMETHODIMP
        get_Headers(
            _COM_Outptr_ wwhh::IHttpContentHeaderCollection **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            return m_Headers.CopyTo(Value);
        }

        STDMETHODIMP
        BufferAllAsync(
            _COM_Outptr_ ContentLengthOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<ContentLengthOperation>> Op;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ContentObject> Self(this);
            Status = HttpQueueWork([Self, Op]()
            {
                rt::ComPtr<wss::IBuffer> Buffer;
                UINT32 Offset;
                UINT32 Count;
                HRESULT Result = Self->Load([Op](UINT64 Loaded) { Op->ReportProgress(Loaded); }, Buffer, &Offset, &Count);
                if (FAILED(Result))
                    Op->Fail(Result);
                else
                    Op->Complete(Count);
            });
            return Abandon(Status, Op, Operation);
        }

        /* The buffer itself when the content covers all of it, a copy of the range otherwise */
        STDMETHODIMP
        ReadAsBufferAsync(
            _COM_Outptr_ ContentBufferOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<ContentBufferOperation>> Op;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ContentObject> Self(this);
            Status = HttpQueueWork([Self, Op]()
            {
                rt::ComPtr<wss::IBuffer> Buffer;
                rt::ComPtr<wss::IBuffer> Result;
                UINT32 Offset;
                UINT32 Count;
                UINT32 Length = 0;
                BYTE *Data;
                HRESULT Status = Self->Load([Op](UINT64 Loaded) { Op->ReportProgress(Loaded); }, Buffer, &Offset, &Count);
                if (SUCCEEDED(Status))
                    Status = Buffer->get_Length(&Length);
                if (SUCCEEDED(Status) && Offset == 0 && Count == Length)
                {
                    Result = Buffer;
                }
                else if (SUCCEEDED(Status))
                {
                    Status = HttpBufferBytes(Buffer.Get(), &Data);
                    if (SUCCEEDED(Status))
                        Status = HttpCopyToBuffer(Data + Offset, Count, Result.Put());
                }
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Result.Get());
            });
            return Abandon(Status, Op, Operation);
        }

        /* An unbuffered stream content hands out its own stream; everything else reads from the buffer */
        STDMETHODIMP
        ReadAsInputStreamAsync(
            _COM_Outptr_ ContentStreamOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<ContentStreamOperation>> Op;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wss::IInputStream> Direct;
            {
                std::scoped_lock Guard(m_Lock);
                if (!m_Buffer)
                    Direct = m_Stream;
            }
            if (Direct)
            {
                Op->Complete(Direct.Get());
                return S_OK;
            }

            rt::ComPtr<ContentObject> Self(this);
            Status = HttpQueueWork([Self, Op]()
            {
                rt::ComPtr<wss::IBuffer> Buffer;
                rt::ComPtr<wss::IInputStream> Stream;
                UINT32 Offset;
                UINT32 Count;
                HRESULT Status = Self->Load([Op](UINT64 Loaded) { Op->ReportProgress(Loaded); }, Buffer, &Offset, &Count);
                if (SUCCEEDED(Status))
                    Status = rt::MakeAs<wss::IInputStream>(new (std::nothrow) BufferedInputStream(Buffer.Get(), Offset, Count), Stream.Put());
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Stream.Get());
            });
            return Abandon(Status, Op, Operation);
        }

        STDMETHODIMP
        ReadAsStringAsync(
            _COM_Outptr_ ContentStringOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<ContentStringOperation>> Op;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ContentObject> Self(this);
            Status = HttpQueueWork([Self, Op]()
            {
                rt::ComPtr<wss::IBuffer> Buffer;
                rt::String Text;
                UINT32 Offset;
                UINT32 Count;
                HRESULT Status = Self->Load([Op](UINT64 Loaded) { Op->ReportProgress(Loaded); }, Buffer, &Offset, &Count);
                if (SUCCEEDED(Status))
                    Status = Self->Decode(Buffer.Get(), Offset, Count, Text.Put());
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Text.Get());
            });
            return Abandon(Status, Op, Operation);
        }

        STDMETHODIMP
        TryComputeLength(
            _Out_ UINT64 *Length,
            _Out_ boolean *Succeeded) override
        {
            if (!Length || !Succeeded)
                return E_POINTER;
            *Length = 0;
            *Succeeded = FALSE;
            if (m_Closed)
                return RO_E_CLOSED;

            std::scoped_lock Guard(m_Lock);
            if (m_Buffer)
            {
                *Length = m_Count;
                *Succeeded = TRUE;
                return S_OK;
            }
            if (!m_RandomAccess)
                return S_OK;
            HRESULT Status = m_RandomAccess->get_Size(Length);
            if (FAILED(Status))
                return Status;
            *Succeeded = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        WriteToStreamAsync(
            _In_ wss::IOutputStream *Output,
            _COM_Outptr_ ContentLengthOperation **Operation) override
        {
            rt::ComPtr<HttpOperation<ContentLengthOperation>> Op;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Output)
                return HttpOriginate(E_POINTER, L"outputStream");
            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = HttpStartOperation(Op, Operation);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ContentObject> Self(this);
            rt::ComPtr<wss::IOutputStream> Target(Output);
            Status = HttpQueueWork([Self, Op, Target]()
            {
                UINT64 Total = 0;
                HRESULT Status = Self->WriteTo(Target.Get(), [Op](UINT64 Sent) { Op->ReportProgress(Sent); }, &Total);
                if (FAILED(Status))
                    Op->Fail(Status);
                else
                    Op->Complete(Total);
            });
            return Abandon(Status, Op, Operation);
        }

        /* Closing the content closes the stream it came from */
        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Closable;

            if (m_Closed.exchange(true))
                return S_OK;
            std::scoped_lock Guard(m_Lock);
            if (m_Stream && SUCCEEDED(m_Stream->QueryInterface(__uuidof(wf::IClosable), Closable.PutVoid())))
                Closable->Close();
            return S_OK;
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            rt::ComPtr<wss::IBuffer> Buffer;
            UINT32 Offset;
            UINT32 Count;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            {
                std::scoped_lock Guard(m_Lock);
                Buffer = m_Buffer;
                Offset = m_Offset;
                Count = m_Count;
            }
            if (!Buffer)
                return rt::MakeString(L"<unbuffered>", Value);
            return Decode(Buffer.Get(), Offset, Count, Value);
        }

    private:
        /* Releases an operation that never got to its worker */
        template <class Interface>
        static HRESULT
        Abandon(
            _In_ HRESULT Status,
            _In_ const rt::ComPtr<HttpOperation<Interface>> &Op,
            _Inout_ Interface **Operation)
        {
            if (SUCCEEDED(Status))
                return S_OK;
            Op->Fail(Status);
            (*Operation)->Release();
            *Operation = nullptr;
            return Status;
        }

        /* Buffers a stream content if needed and returns the byte range */
        HRESULT
        Load(
            _In_ const std::function<void(UINT64)> &Progress,
            _Out_ rt::ComPtr<wss::IBuffer> &Buffer,
            _Out_ UINT32 *Offset,
            _Out_ UINT32 *Count)
        {
            std::scoped_lock Loading(m_LoadLock);
            rt::ComPtr<wss::IInputStream> Stream;

            {
                std::scoped_lock Guard(m_Lock);
                if (m_Buffer)
                {
                    Buffer = m_Buffer;
                    *Offset = m_Offset;
                    *Count = m_Count;
                    return S_OK;
                }
                Stream = m_Stream;
            }
            if (!Stream)
                return E_ILLEGAL_METHOD_CALL;
            if (m_Closed)
                return RO_E_CLOSED;

            std::vector<BYTE> Bytes;
            HRESULT Status = ReadToEnd(Stream.Get(), Progress, Bytes);
            if (FAILED(Status))
                return Status;
            rt::ComPtr<wss::IBuffer> Loaded;
            Status = HttpCopyToBuffer(Bytes.data(), static_cast<UINT32>(Bytes.size()), Loaded.Put());
            if (FAILED(Status))
                return Status;

            std::scoped_lock Guard(m_Lock);
            m_Buffer = Loaded;
            m_Offset = 0;
            m_Count = static_cast<UINT32>(Bytes.size());
            Buffer = m_Buffer;
            *Offset = 0;
            *Count = m_Count;
            return S_OK;
        }

        HRESULT
        Decode(
            _In_ wss::IBuffer *Buffer,
            _In_ UINT32 Offset,
            _In_ UINT32 Count,
            _Out_ HSTRING *Text)
        {
            BYTE *Data;

            *Text = nullptr;
            HRESULT Status = HttpBufferBytes(Buffer, &Data);
            if (FAILED(Status))
                return Status;
            Data += Offset;
            const std::wstring Charset = PickCharset(m_Headers.Get(), Data, Count);
            return DecodeText(Charset, Data, Count, Text);
        }

        HRESULT
        WriteTo(
            _In_ wss::IOutputStream *Output,
            _In_ const std::function<void(UINT64)> &Progress,
            _Out_ UINT64 *Total)
        {
            rt::ComPtr<wss::IBuffer> Buffer;
            rt::ComPtr<wss::IInputStream> Source;
            UINT32 Offset;
            UINT32 Count;
            UINT32 Length = 0;

            *Total = 0;
            {
                std::scoped_lock Guard(m_Lock);
                Buffer = m_Buffer;
                Offset = m_Offset;
                Count = m_Count;
                if (!Buffer)
                {
                    if (!m_Consumed)
                    {
                        Source = m_Stream;
                        m_Consumed = true;
                    }
                    else if (m_RandomAccess)
                    {
                        HRESULT Status = m_RandomAccess->GetInputStreamAt(m_StartPosition, Source.Put());
                        if (FAILED(Status))
                            return Status;
                    }
                    else
                    {
                        return E_ILLEGAL_METHOD_CALL;
                    }
                }
            }

            if (!Buffer)
                return CopyStream(Source.Get(), Output, Progress, Total);

            HRESULT Status = Buffer->get_Length(&Length);
            if (FAILED(Status))
                return Status;
            rt::ComPtr<wss::IBuffer> Range = Buffer;
            if (Offset != 0 || Count != Length)
            {
                BYTE *Data;
                Range.Reset();
                Status = HttpBufferBytes(Buffer.Get(), &Data);
                if (SUCCEEDED(Status))
                    Status = HttpCopyToBuffer(Data + Offset, Count, Range.Put());
                if (FAILED(Status))
                    return Status;
            }
            UINT32 Written = 0;
            if (Count)
            {
                Status = WriteAll(Output, Range.Get(), &Written);
                if (FAILED(Status))
                    return Status;
            }
            *Total = Written;
            if (Progress)
                Progress(Written);
            return S_OK;
        }

        ContentKind m_Kind;
        std::mutex m_Lock;
        std::mutex m_LoadLock;
        std::atomic<bool> m_Closed{ false };
        rt::ComPtr<wwhh::IHttpContentHeaderCollection> m_Headers;
        rt::ComPtr<wss::IBuffer> m_Buffer;
        UINT32 m_Offset = 0;
        UINT32 m_Count = 0;
        rt::ComPtr<wss::IInputStream> m_Stream;
        rt::ComPtr<wss::IRandomAccessStream> m_RandomAccess;
        UINT64 m_StartPosition = 0;
        bool m_Consumed = false;
    };

    HRESULT
    CreateStringContent(
        _In_ HSTRING Text,
        _In_ wss::UnicodeEncoding Encoding,
        _In_ std::wstring_view MediaType,
        _COM_Outptr_ wwh::IHttpContent **Content)
    {
        static constexpr PCWSTR EncodingNames[] = { L"UTF-8", L"UTF-16LE", L"UTF-16BE" };
        std::vector<BYTE> Bytes;
        rt::ComPtr<wwhh::IHttpMediaTypeHeaderValue> ContentType;
        rt::StringReference Charset(EncodingNames[Encoding]);

        *Content = nullptr;
        HRESULT Status = EncodeText(rt::View(Text), Encoding, Bytes);
        if (FAILED(Status))
            return Status;
        rt::ComPtr<ContentObject> Created = rt::Make<ContentObject>(ContentKind::String);
        if (!Created)
            return E_OUTOFMEMORY;
        Status = Created->InitializeFromBytes(Bytes);
        if (SUCCEEDED(Status))
            Status = HttpCreateMediaType(MediaType, ContentType.Put());
        if (SUCCEEDED(Status))
            Status = ContentType->put_CharSet(Charset.Get());
        if (SUCCEEDED(Status))
            Status = Created->Headers()->put_ContentType(ContentType.Get());
        if (FAILED(Status))
            return Status;
        *Content = Created.Detach();
        return S_OK;
    }

    class StringContentFactory final : public rt::ActivationFactory<StringContentFactory, wwh::IHttpStringContentFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpStringContent"; }

        STDMETHODIMP
        CreateFromString(
            _In_ HSTRING Content,
            _COM_Outptr_ wwh::IHttpContent **Value) override
        {
            return CreateFromStringWithEncodingAndMediaType(Content, wss::UnicodeEncoding_Utf8, nullptr, Value);
        }

        STDMETHODIMP
        CreateFromStringWithEncoding(
            _In_ HSTRING Content,
            _In_ wss::UnicodeEncoding Encoding,
            _COM_Outptr_ wwh::IHttpContent **Value) override
        {
            return CreateFromStringWithEncodingAndMediaType(Content, Encoding, nullptr, Value);
        }

        /* A missing media type means text/plain */
        STDMETHODIMP
        CreateFromStringWithEncodingAndMediaType(
            _In_ HSTRING Content,
            _In_ wss::UnicodeEncoding Encoding,
            _In_opt_ HSTRING MediaType,
            _COM_Outptr_ wwh::IHttpContent **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (static_cast<UINT32>(Encoding) > wss::UnicodeEncoding_Utf16BE)
                return HttpOriginate(E_INVALIDARG, L"encoding");
            const std::wstring_view Type = WindowsIsStringEmpty(MediaType) ? std::wstring_view(L"text/plain") : rt::View(MediaType);
            return CreateStringContent(Content, Encoding, Type, Value);
        }
    };

    class BufferContentFactory final : public rt::ActivationFactory<BufferContentFactory, wwh::IHttpBufferContentFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpBufferContent"; }

        STDMETHODIMP
        CreateFromBuffer(
            _In_ wss::IBuffer *Content,
            _COM_Outptr_ wwh::IHttpContent **Value) override
        {
            UINT32 Length = 0;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Content)
                return HttpOriginate(E_POINTER, L"content");
            HRESULT Status = Content->get_Length(&Length);
            if (FAILED(Status))
                return Status;
            return CreateFromBufferWithOffset(Content, 0, Length, Value);
        }

        STDMETHODIMP
        CreateFromBufferWithOffset(
            _In_ wss::IBuffer *Content,
            _In_ UINT32 Offset,
            _In_ UINT32 Count,
            _COM_Outptr_ wwh::IHttpContent **Value) override
        {
            UINT32 Length = 0;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Content)
                return HttpOriginate(E_POINTER, L"content");
            HRESULT Status = Content->get_Length(&Length);
            if (FAILED(Status))
                return Status;
            if (Offset > Length)
                return HttpOriginate(E_INVALIDARG, L"offset");
            if (Count > Length - Offset)
                return HttpOriginate(E_INVALIDARG, L"count");

            rt::ComPtr<ContentObject> Created = rt::Make<ContentObject>(ContentKind::Buffer);
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->InitializeFromBuffer(Content, Offset, Count);
            if (FAILED(Status))
                return Status;
            *Value = Created.Detach();
            return S_OK;
        }
    };

    class StreamContentFactory final : public rt::ActivationFactory<StreamContentFactory, wwh::IHttpStreamContentFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.HttpStreamContent"; }

        STDMETHODIMP
        CreateFromInputStream(
            _In_ wss::IInputStream *Content,
            _COM_Outptr_ wwh::IHttpContent **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Content)
                return HttpOriginate(E_POINTER, L"content");
            return HttpCreateStreamContent(Content, Value);
        }
    };
}

HRESULT
HttpCreateStreamContent(
    _In_ wss::IInputStream *Stream,
    _COM_Outptr_ wwh::IHttpContent **Content)
{
    *Content = nullptr;
    rt::ComPtr<ContentObject> Created = rt::Make<ContentObject>(ContentKind::Stream);
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->InitializeFromStream(Stream);
    if (FAILED(Status))
        return Status;
    *Content = Created.Detach();
    return S_OK;
}

HRESULT
HttpLoadContent(
    _In_ wwh::IHttpContent *Content,
    _In_opt_ std::function<void(UINT64)> Progress,
    _COM_Outptr_ wss::IBuffer **Buffer)
{
    rt::ComPtr<ContentLengthOperation> BufferAll;
    rt::ComPtr<ContentBufferOperation> Read;
    UINT64 Length;

    *Buffer = nullptr;
    HRESULT Status = Content->BufferAllAsync(BufferAll.Put());
    if (FAILED(Status))
        return Status;
    if (Progress)
    {
        auto Handler = rt::MakeDelegate<wf::IAsyncOperationProgressHandler<UINT64, UINT64>>(
            [Progress](ContentLengthOperation *, UINT64 Loaded) -> HRESULT
        {
            Progress(Loaded);
            return S_OK;
        });
        if (Handler)
            BufferAll->put_Progress(Handler.Get());
    }
    Status = HttpAwait(BufferAll.Get(), &Length);
    if (FAILED(Status))
        return Status;
    Status = Content->ReadAsBufferAsync(Read.Put());
    if (FAILED(Status))
        return Status;
    return HttpAwait(Read.Get(), Buffer);
}

HRESULT
HttpCreateStringContentFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<StringContentFactory>(Factory);
}

HRESULT
HttpCreateBufferContentFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<BufferContentFactory>(Factory);
}

HRESULT
HttpCreateStreamContentFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<StreamContentFactory>(Factory);
}
