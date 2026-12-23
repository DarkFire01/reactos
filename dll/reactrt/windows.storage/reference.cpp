/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Streams.RandomAccessStreamReference
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.storage.hpp"
#include <urlmon.h>
#include <wincodec.h>
#include <string>

namespace
{
    using OpenOperation = rt::AsyncOperation<WsOpenOperation>;
    using FileOpenOperation = wf::IAsyncOperation<wss::IRandomAccessStream *>;
    using FileLookupOperation = wf::IAsyncOperation<ws::StorageFile *>;

    const CLSID CLSID_WsImagingFactory2 = { 0x317d06e8, 0x5f24, 0x433d, { 0xbd, 0xf7, 0x79, 0xce, 0x68, 0xd8, 0xab, 0xc2 } };
    const GUID GUID_WsVendorMicrosoftBuiltIn = { 0x257a30fd, 0x06b6, 0x462b, { 0xae, 0xa4, 0x63, 0xf7, 0x0b, 0x86, 0xe5, 0x33 } };

    /* Bind flags a reference made from a URI downloads with */
    constexpr DWORD DefaultBindFlags = BINDF_RESYNCHRONIZE | BINDF_NO_UI;

    enum class ReferenceKind
    {
        File,
        Uri,
        Stream
    };

    /* A stream opened through a reference: everything goes to the stream, plus the content type found when opening */
    class ContentStream final : public rt::Object<ContentStream, wss::IRandomAccessStreamWithContentType, wss::IRandomAccessStream, wf::IClosable,
                                                  wss::IInputStream, wss::IOutputStream, wss::IContentTypeProvider>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IRandomAccessStream"; }

        HRESULT
        Initialize(
            _In_ wss::IRandomAccessStream *Inner,
            _In_ std::wstring_view ContentType) noexcept
        {
            const HRESULT Status = m_Inner.Set(Inner);
            if (FAILED(Status))
                return Status;
            return m_ContentType.Set(ContentType);
        }

        STDMETHODIMP
        get_Size(
            UINT64 *Value) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->get_Size(Value);
        }

        STDMETHODIMP
        put_Size(
            UINT64 Value) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->put_Size(Value);
        }

        STDMETHODIMP
        GetInputStreamAt(
            UINT64 Position,
            wss::IInputStream **Stream) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->GetInputStreamAt(Position, Stream);
        }

        STDMETHODIMP
        GetOutputStreamAt(
            UINT64 Position,
            wss::IOutputStream **Stream) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->GetOutputStreamAt(Position, Stream);
        }

        STDMETHODIMP
        get_Position(
            UINT64 *Value) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->get_Position(Value);
        }

        STDMETHODIMP
        Seek(
            UINT64 Position) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->Seek(Position);
        }

        STDMETHODIMP
        CloneStream(
            wss::IRandomAccessStream **Stream) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->CloneStream(Stream);
        }

        STDMETHODIMP
        get_CanRead(
            boolean *Value) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->get_CanRead(Value);
        }

        STDMETHODIMP
        get_CanWrite(
            boolean *Value) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            const HRESULT Status = Resolve(&Inner);
            return FAILED(Status) ? Status : Inner->get_CanWrite(Value);
        }

        STDMETHODIMP
        ReadAsync(
            wss::IBuffer *Buffer,
            UINT32 Count,
            wss::InputStreamOptions Options,
            WsReadOperation **Operation) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            rt::ComPtr<wss::IInputStream> Input;
            HRESULT Status = Resolve(&Inner);
            if (SUCCEEDED(Status))
                Status = Inner.As(Input);
            return FAILED(Status) ? Status : Input->ReadAsync(Buffer, Count, Options, Operation);
        }

        STDMETHODIMP
        WriteAsync(
            wss::IBuffer *Buffer,
            WsWriteOperation **Operation) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            rt::ComPtr<wss::IOutputStream> Output;
            HRESULT Status = Resolve(&Inner);
            if (SUCCEEDED(Status))
                Status = Inner.As(Output);
            return FAILED(Status) ? Status : Output->WriteAsync(Buffer, Operation);
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            rt::ComPtr<wss::IOutputStream> Output;
            HRESULT Status = Resolve(&Inner);
            if (SUCCEEDED(Status))
                Status = Inner.As(Output);
            return FAILED(Status) ? Status : Output->FlushAsync(Operation);
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wss::IRandomAccessStream> Inner;
            rt::ComPtr<wf::IClosable> Closable;
            HRESULT Status = Resolve(&Inner);
            if (SUCCEEDED(Status))
                Status = Inner.As(Closable);
            return FAILED(Status) ? Status : Closable->Close();
        }

        STDMETHODIMP
        get_ContentType(
            HSTRING *Value) override
        {
            return m_ContentType.CopyTo(Value);
        }

    private:
        HRESULT
        Resolve(
            _Out_ rt::ComPtr<wss::IRandomAccessStream> *Inner) noexcept
        {
            const HRESULT Status = m_Inner.Get(Inner->Put());
            if (SUCCEEDED(Status) && !*Inner)
                return E_INVALIDARG;
            return Status;
        }

        WsAgile<wss::IRandomAccessStream> m_Inner;
        rt::String m_ContentType;
    };

    /* Collects the MIME type a download reports; the one the server sent wins over a guessed one */
    class ContentTypeCallback final : public IBindStatusCallback
    {
    public:
        explicit ContentTypeCallback(
            DWORD BindFlags) noexcept : m_BindFlags(BindFlags)
        {
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IBindStatusCallback)))
            {
                *Object = static_cast<IBindStatusCallback *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        OnStartBinding(
            DWORD Reserved,
            IBinding *Binding) override
        {
            UNREFERENCED_PARAMETER(Reserved);
            UNREFERENCED_PARAMETER(Binding);
            return S_OK;
        }

        STDMETHODIMP
        GetPriority(
            LONG *Priority) override
        {
            UNREFERENCED_PARAMETER(Priority);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        OnLowResource(
            DWORD Reserved) override
        {
            UNREFERENCED_PARAMETER(Reserved);
            return S_OK;
        }

        STDMETHODIMP
        OnProgress(
            ULONG Progress,
            ULONG ProgressMax,
            ULONG StatusCode,
            LPCWSTR StatusText) override
        {
            UNREFERENCED_PARAMETER(Progress);
            UNREFERENCED_PARAMETER(ProgressMax);

            std::scoped_lock Lock(m_Lock);
            try
            {
                if (StatusCode == BINDSTATUS_MIMETYPEAVAILABLE && !m_FromServer)
                {
                    m_MimeType = StatusText ? StatusText : L"";
                }
                else if (StatusCode == BINDSTATUS_SERVER_MIMETYPEAVAILABLE)
                {
                    m_MimeType = StatusText ? StatusText : L"";
                    m_FromServer = true;
                }
            }
            catch (...)
            {
            }
            return S_OK;
        }

        STDMETHODIMP
        OnStopBinding(
            HRESULT Result,
            LPCWSTR Error) override
        {
            UNREFERENCED_PARAMETER(Result);
            UNREFERENCED_PARAMETER(Error);
            return S_OK;
        }

        STDMETHODIMP
        GetBindInfo(
            DWORD *BindFlags,
            BINDINFO *Info) override
        {
            UNREFERENCED_PARAMETER(Info);
            if (!BindFlags)
                return E_POINTER;
            *BindFlags = m_BindFlags;
            return S_OK;
        }

        STDMETHODIMP
        OnDataAvailable(
            DWORD Flags,
            DWORD Size,
            FORMATETC *Format,
            STGMEDIUM *Medium) override
        {
            UNREFERENCED_PARAMETER(Flags);
            UNREFERENCED_PARAMETER(Size);
            UNREFERENCED_PARAMETER(Format);
            UNREFERENCED_PARAMETER(Medium);
            return S_OK;
        }

        STDMETHODIMP
        OnObjectAvailable(
            REFIID Iid,
            IUnknown *Object) override
        {
            UNREFERENCED_PARAMETER(Iid);
            UNREFERENCED_PARAMETER(Object);
            return S_OK;
        }

        std::wstring
        MimeType()
        {
            std::scoped_lock Lock(m_Lock);
            return m_MimeType;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        std::mutex m_Lock;
        std::wstring m_MimeType;
        bool m_FromServer = false;
        DWORD m_BindFlags;
    };

    /* The first MIME type a built-in image decoder claims for the stream, or nothing */
    std::wstring
    ContentTypeFromImage(
        _In_ wss::IRandomAccessStream *Stream)
    {
        rt::ComPtr<IStream> Classic;
        rt::ComPtr<IWICImagingFactory> Factory;
        rt::ComPtr<IWICBitmapDecoder> Decoder;
        rt::ComPtr<IWICBitmapDecoderInfo> DecoderInfo;
        rt::ComPtr<IWICBitmapCodecInfo> CodecInfo;
        UINT Length = 0;

        if (FAILED(WsCreateStreamOverRandomAccessStream(Stream, IID_IStream, Classic.PutVoid())) ||
            FAILED(CoCreateInstance(CLSID_WsImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), Factory.PutVoid())) ||
            FAILED(Factory->CreateDecoderFromStream(Classic.Get(), &GUID_WsVendorMicrosoftBuiltIn, WICDecodeMetadataCacheOnDemand, Decoder.Put())) ||
            FAILED(Decoder->GetDecoderInfo(DecoderInfo.Put())) ||
            FAILED(DecoderInfo->QueryInterface(__uuidof(IWICBitmapCodecInfo), CodecInfo.PutVoid())) ||
            FAILED(CodecInfo->GetMimeTypes(0, nullptr, &Length)) || !Length)
        {
            return std::wstring();
        }

        std::wstring Types(Length, L'\0');
        if (FAILED(CodecInfo->GetMimeTypes(Length, Types.data(), &Length)))
            return std::wstring();
        Types.resize(wcsnlen(Types.c_str(), Types.size()));
        return Types;
    }

    HRESULT
    OpenFile(
        _In_ ws::IStorageFile *File,
        _Out_ rt::ComPtr<wss::IRandomAccessStream> *Stream,
        _Out_ std::wstring *ContentType)
    {
        rt::ComPtr<FileOpenOperation> Pending;
        rt::String Type;

        HRESULT Status = File->OpenAsync(ws::FileAccessMode_Read, Pending.Put());
        if (SUCCEEDED(Status) && !Pending)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = WsWait(Pending.Get());
        if (SUCCEEDED(Status))
            Status = Pending->GetResults(Stream->Put());
        if (SUCCEEDED(Status))
            Status = File->get_ContentType(Type.Put());
        if (SUCCEEDED(Status))
            *ContentType = Type.View();
        return Status;
    }

    HRESULT
    OpenDownload(
        _In_ wf::IUriRuntimeClass *Uri,
        _In_ DWORD BindFlags,
        _Out_ rt::ComPtr<wss::IRandomAccessStream> *Stream,
        _Out_ std::wstring *ContentType)
    {
        rt::String Raw;
        rt::ComPtr<IMoniker> Moniker;
        rt::ComPtr<IBindCtx> Context;
        rt::ComPtr<IStream> Downloaded;
        BIND_OPTS Options;

        HRESULT Status = Uri->get_RawUri(Raw.Put());
        if (SUCCEEDED(Status))
            Status = CreateURLMoniker(nullptr, WindowsGetStringRawBuffer(Raw.Get(), nullptr), Moniker.Put());
        if (SUCCEEDED(Status))
            Status = CreateBindCtx(0, Context.Put());
        if (SUCCEEDED(Status))
        {
            ZeroMemory(&Options, sizeof(Options));
            Options.cbStruct = sizeof(Options);
            Status = Context->SetBindOptions(&Options);
        }
        if (FAILED(Status))
            return Status;

        ContentTypeCallback *Callback = new (std::nothrow) ContentTypeCallback(BindFlags);
        if (!Callback)
            return E_OUTOFMEMORY;
        rt::ComPtr<IBindStatusCallback> Registered;
        Registered.Attach(Callback);

        Status = RegisterBindStatusCallback(Context.Get(), Registered.Get(), nullptr, 0);
        if (SUCCEEDED(Status))
            Status = Moniker->BindToStorage(Context.Get(), nullptr, IID_IStream, Downloaded.PutVoid());
        if (SUCCEEDED(Status) && !Downloaded)
            Status = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        if (SUCCEEDED(Status))
            Status = WsCreateRandomAccessStreamOverStream(Downloaded.Get(), 0, __uuidof(wss::IRandomAccessStream), Stream->PutVoid());
        if (SUCCEEDED(Status))
            *ContentType = Callback->MimeType();
        return Status;
    }

    /* Web addresses are downloaded; package and app data addresses go through Windows.Storage.StorageFile */
    HRESULT
    OpenUri(
        _In_ wf::IUriRuntimeClass *Uri,
        _In_ DWORD BindFlags,
        _Out_ rt::ComPtr<wss::IRandomAccessStream> *Stream,
        _Out_ std::wstring *ContentType)
    {
        rt::String Scheme;

        HRESULT Status = Uri->get_SchemeName(Scheme.Put());
        if (FAILED(Status))
            return Status;

        const std::wstring_view Name = Scheme.View();
        if (Name == L"http" || Name == L"https")
            return OpenDownload(Uri, BindFlags, Stream, ContentType);
        if (Name != L"ms-appx" && Name != L"ms-appdata")
        {
            RoOriginateError(E_NOTIMPL, nullptr);
            return E_NOTIMPL;
        }

        rt::ComPtr<ws::IStorageFileStatics> Files;
        rt::ComPtr<FileLookupOperation> Pending;
        rt::ComPtr<ws::IStorageFile> File;
        rt::StringReference ClassId(L"Windows.Storage.StorageFile");

        Status = RoGetActivationFactory(ClassId.Get(), __uuidof(ws::IStorageFileStatics), Files.PutVoid());
        if (SUCCEEDED(Status))
            Status = Files->GetFileFromApplicationUriAsync(Uri, Pending.Put());
        if (SUCCEEDED(Status) && !Pending)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = WsWait(Pending.Get());
        if (SUCCEEDED(Status))
            Status = Pending->GetResults(File.Put());
        if (SUCCEEDED(Status) && !File)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = OpenFile(File.Get(), Stream, ContentType);
        return Status;
    }

    class RandomAccessStreamReference final : public rt::Object<RandomAccessStreamReference, wss::IRandomAccessStreamReference>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.RandomAccessStreamReference"; }

        HRESULT
        InitializeStream(
            _In_ wss::IRandomAccessStream *Stream) noexcept
        {
            m_Kind = ReferenceKind::Stream;
            return m_Stream.Set(Stream);
        }

        HRESULT
        InitializeFile(
            _In_ ws::IStorageFile *File) noexcept
        {
            m_Kind = ReferenceKind::File;
            return m_File.Set(File);
        }

        HRESULT
        InitializeUri(
            _In_ wf::IUriRuntimeClass *Uri,
            _In_ DWORD BindFlags) noexcept
        {
            m_Kind = ReferenceKind::Uri;
            m_BindFlags = BindFlags;
            return m_Uri.Set(Uri);
        }

        /* Opens on the thread pool; the result is always a new stream that also carries a content type */
        STDMETHODIMP
        OpenReadAsync(
            WsOpenOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;

            rt::ComPtr<OpenOperation> Open = rt::Make<OpenOperation>();
            if (!Open)
                return E_OUTOFMEMORY;
            rt::ComPtr<RandomAccessStreamReference> Self(this);
            const HRESULT Status = WsQueue([Self, Open]() {
                Self->RunOpen(Open.Get());
            });
            if (FAILED(Status))
                return Status;
            *Operation = Open.Detach();
            return S_OK;
        }

    private:
        VOID
        RunOpen(
            _In_ OpenOperation *Open) noexcept
        {
            rt::ComPtr<wss::IRandomAccessStream> Stream;
            rt::ComPtr<ContentStream> Result;
            HRESULT Status;

            try
            {
                std::wstring ContentType;
                Status = OpenSync(&Stream, &ContentType);
                if (SUCCEEDED(Status))
                {
                    Result = rt::Make<ContentStream>();
                    Status = Result ? Result->Initialize(Stream.Get(), ContentType) : E_OUTOFMEMORY;
                }
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }

            wf::AsyncStatus Now = wf::AsyncStatus_Started;
            Open->get_Status(&Now);
            if (Now == wf::AsyncStatus_Canceled)
                Open->ReportCanceled();
            else if (FAILED(Status))
                Open->Fail(Status);
            else
                Open->Complete(Result.Get());
        }

        HRESULT
        OpenSync(
            _Out_ rt::ComPtr<wss::IRandomAccessStream> *Stream,
            _Out_ std::wstring *ContentType)
        {
            HRESULT Status;

            switch (m_Kind)
            {
                case ReferenceKind::Stream:
                {
                    rt::ComPtr<wss::IRandomAccessStream> Original;
                    Status = m_Stream.Get(Original.Put());
                    if (SUCCEEDED(Status) && !Original)
                        Status = E_UNEXPECTED;
                    if (SUCCEEDED(Status))
                        Status = Original->CloneStream(Stream->Put());
                    if (SUCCEEDED(Status) && !*Stream)
                        Status = E_UNEXPECTED;
                    if (FAILED(Status))
                        return Status;
                    *ContentType = ContentTypeFromImage(Stream->Get());
                    return (*Stream)->Seek(0);
                }

                case ReferenceKind::File:
                {
                    rt::ComPtr<ws::IStorageFile> File;
                    Status = m_File.Get(File.Put());
                    if (SUCCEEDED(Status) && !File)
                        Status = E_UNEXPECTED;
                    return FAILED(Status) ? Status : OpenFile(File.Get(), Stream, ContentType);
                }

                case ReferenceKind::Uri:
                {
                    rt::ComPtr<wf::IUriRuntimeClass> Uri;
                    Status = m_Uri.Get(Uri.Put());
                    if (SUCCEEDED(Status) && !Uri)
                        Status = E_UNEXPECTED;
                    return FAILED(Status) ? Status : OpenUri(Uri.Get(), m_BindFlags, Stream, ContentType);
                }
            }
            return E_UNEXPECTED;
        }

        ReferenceKind m_Kind = ReferenceKind::Stream;
        WsAgile<wss::IRandomAccessStream> m_Stream;
        WsAgile<ws::IStorageFile> m_File;
        WsAgile<wf::IUriRuntimeClass> m_Uri;
        DWORD m_BindFlags = 0;
    };

    class StreamReferenceStatics final : public rt::ActivationFactory<StreamReferenceStatics, wss::IRandomAccessStreamReferenceStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.RandomAccessStreamReference"; }

        STDMETHODIMP
        CreateFromFile(
            ws::IStorageFile *File,
            wss::IRandomAccessStreamReference **Reference) override
        {
            if (!Reference)
                return E_POINTER;
            *Reference = nullptr;
            if (!File)
                return WsReportError(E_POINTER, L"file");

            rt::ComPtr<RandomAccessStreamReference> Created = rt::Make<RandomAccessStreamReference>();
            return Finish(Created, Created ? Created->InitializeFile(File) : E_OUTOFMEMORY, Reference);
        }

        STDMETHODIMP
        CreateFromUri(
            wf::IUriRuntimeClass *Uri,
            wss::IRandomAccessStreamReference **Reference) override
        {
            if (!Reference)
                return E_POINTER;
            *Reference = nullptr;
            if (!Uri)
                return WsReportError(E_POINTER, L"uri");

            rt::ComPtr<RandomAccessStreamReference> Created = rt::Make<RandomAccessStreamReference>();
            return Finish(Created, Created ? Created->InitializeUri(Uri, DefaultBindFlags) : E_OUTOFMEMORY, Reference);
        }

        STDMETHODIMP
        CreateFromStream(
            wss::IRandomAccessStream *Stream,
            wss::IRandomAccessStreamReference **Reference) override
        {
            if (!Reference)
                return E_POINTER;
            *Reference = nullptr;
            if (!Stream)
                return WsReportError(E_POINTER, L"stream");

            rt::ComPtr<RandomAccessStreamReference> Created = rt::Make<RandomAccessStreamReference>();
            return Finish(Created, Created ? Created->InitializeStream(Stream) : E_OUTOFMEMORY, Reference);
        }

    private:
        static HRESULT
        Finish(
            _In_ rt::ComPtr<RandomAccessStreamReference> &Created,
            _In_ HRESULT Status,
            _Outptr_ wss::IRandomAccessStreamReference **Reference) noexcept
        {
            if (FAILED(Status))
                return Status;
            *Reference = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
WsCreateStreamReferenceFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<StreamReferenceStatics>(Factory);
}

/* Used by the storage file classes so OpenReadAsync answers with a content type */
HRESULT
WsCreateContentStream(
    _In_ wss::IRandomAccessStream *Stream,
    _In_ std::wstring_view ContentType,
    _Outptr_ wss::IRandomAccessStreamWithContentType **Result) noexcept
{
    *Result = nullptr;
    rt::ComPtr<ContentStream> Created = rt::Make<ContentStream>();
    if (!Created)
        return E_OUTOFMEMORY;
    const HRESULT Status = Created->Initialize(Stream, ContentType);
    if (FAILED(Status))
        return Status;
    *Result = Created.Detach();
    return S_OK;
}
