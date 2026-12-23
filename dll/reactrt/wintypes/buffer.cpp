/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Streams.Buffer and the buffer marshaler
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

namespace wss = ABI::Windows::Storage::Streams;
namespace wf = ABI::Windows::Foundation;
using Windows::Storage::Streams::IBufferByteAccess;
using Windows::Foundation::IMemoryBufferByteAccess;

/* Unmarshal class Windows names for buffers leaving the process: {f6c29334-47dc-4397-9150-f549cf1d4861} */
const CLSID CLSID_WtBufferProxy = { 0xf6c29334, 0x47dc, 0x4397, { 0x91, 0x50, 0xf5, 0x49, 0xcf, 0x1d, 0x48, 0x61 } };

namespace
{
    /*
     * Marshals buffers by value: within the process through the free-threaded marshaler, anywhere else
     * as the capacity, the length and the bytes up to the length.
     */
    class BufferMarshaler final : public IMarshal
    {
    public:
        BufferMarshaler() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~BufferMarshaler()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        HRESULT
        Initialize() noexcept
        {
            return CoCreateFreeThreadedMarshaler(static_cast<IMarshal *>(this), m_FreeThreaded.Put());
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IMarshal) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<IMarshal *>(this);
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
        GetUnmarshalClass(
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags,
            CLSID *Clsid) override
        {
            if (Context == MSHCTX_INPROC)
            {
                rt::ComPtr<IMarshal> Inner = m_FreeThreaded.TryAs<IMarshal>();
                if (!Inner)
                    return E_OUTOFMEMORY;
                return Inner->GetUnmarshalClass(Iid, Object, Context, ContextData, Flags, Clsid);
            }
            *Clsid = CLSID_WtBufferProxy;
            return S_OK;
        }

        STDMETHODIMP
        GetMarshalSizeMax(
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags,
            DWORD *Size) override
        {
            if (!Object)
                return E_POINTER;
            if (Context == MSHCTX_INPROC)
            {
                rt::ComPtr<IMarshal> Inner = m_FreeThreaded.TryAs<IMarshal>();
                if (!Inner)
                    return E_OUTOFMEMORY;
                const HRESULT Status = Inner->GetMarshalSizeMax(Iid, Object, Context, ContextData, Flags, Size);
                return FAILED(Status) ? Status : S_OK;
            }

            rt::ComPtr<wss::IBuffer> Buffer;
            HRESULT Status = static_cast<IUnknown *>(Object)->QueryInterface(__uuidof(wss::IBuffer), Buffer.PutVoid());
            UINT32 Length = 0;
            if (SUCCEEDED(Status))
                Status = Buffer->get_Length(&Length);
            if (FAILED(Status))
                return Status;
            *Size = Length + 2 * sizeof(UINT32);
            return S_OK;
        }

        STDMETHODIMP
        MarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags) override
        {
            if (Context == MSHCTX_INPROC)
            {
                rt::ComPtr<IMarshal> Inner = m_FreeThreaded.TryAs<IMarshal>();
                if (!Inner)
                    return E_OUTOFMEMORY;
                return Inner->MarshalInterface(Stream, Iid, Object, Context, ContextData, Flags);
            }

            BYTE *Data = nullptr;
            UINT32 Header[2] = {};
            HRESULT Status = WtBufferBytes(static_cast<IUnknown *>(Object), &Data, &Header[0], &Header[1]);
            if (FAILED(Status))
                return Status;

            Status = WriteAll(Stream, &Header[0], sizeof(Header[0]));
            if (SUCCEEDED(Status))
                Status = WriteAll(Stream, &Header[1], sizeof(Header[1]));
            if (SUCCEEDED(Status))
                Status = WriteAll(Stream, Data, Header[1]);
            return Status;
        }

        /* Data only ever comes back through the proxy class, so this end never reads any */
        STDMETHODIMP
        UnmarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void **Object) override
        {
            UNREFERENCED_PARAMETER(Stream);
            UNREFERENCED_PARAMETER(Iid);
            UNREFERENCED_PARAMETER(Object);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ReleaseMarshalData(
            IStream *Stream) override
        {
            UNREFERENCED_PARAMETER(Stream);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        DisconnectObject(
            DWORD Reserved) override
        {
            UNREFERENCED_PARAMETER(Reserved);
            return E_NOTIMPL;
        }

    private:
        static HRESULT
        WriteAll(
            IStream *Stream,
            const void *Data,
            ULONG Size)
        {
            ULONG Written = 0;
            const HRESULT Status = Stream->Write(Data, Size, &Written);
            if (FAILED(Status))
                return Status;
            return Written == Size ? S_OK : E_FAIL;
        }

        std::atomic<ULONG> m_References{ 1 };
        rt::ComPtr<IUnknown> m_FreeThreaded;
    };

    /*
     * A buffer over memory it owns, or a window into another buffer's memory that keeps that buffer
     * alive. Only buffers made through the factory call themselves Windows.Storage.Streams.Buffer.
     */
    class ByteBuffer final
        : public rt::Object<ByteBuffer, wss::IBuffer, rt::Cloaked<IBufferByteAccess>, rt::Cloaked<IMarshal>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IBuffer"; }

        ByteBuffer(
            BYTE *Data,
            UINT32 Capacity,
            bool Public,
            IUnknown *Owner) noexcept : m_Data(Data), m_Capacity(Capacity), m_Public(Public), m_Owner(Owner)
        {
        }

        ~ByteBuffer()
        {
            if (!m_Owner)
                delete[] m_Data;
            if (IMarshal *Marshaler = m_Marshaler.load())
                Marshaler->Release();
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *Name) override
        {
            return rt::MakeString(m_Public ? L"Windows.Storage.Streams.Buffer" : ClassName(), Name);
        }

        STDMETHODIMP
        get_Capacity(
            UINT32 *Capacity) override
        {
            if (!Capacity)
                return E_POINTER;
            *Capacity = m_Capacity;
            return S_OK;
        }

        STDMETHODIMP
        get_Length(
            UINT32 *Length) override
        {
            if (!Length)
                return E_POINTER;
            *Length = m_Length.load();
            return S_OK;
        }

        STDMETHODIMP
        put_Length(
            UINT32 Length) override
        {
            if (Length > m_Capacity)
                return E_INVALIDARG;
            m_Length.store(Length);
            return S_OK;
        }

        STDMETHODIMP
        Buffer(
            BYTE **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Data;
            return S_OK;
        }

        STDMETHODIMP
        GetUnmarshalClass(
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags,
            CLSID *Clsid) override
        {
            HRESULT Status = EnsureMarshaler();
            if (SUCCEEDED(Status))
                Status = m_Marshaler.load()->GetUnmarshalClass(Iid, Object, Context, ContextData, Flags, Clsid);
            return Status;
        }

        STDMETHODIMP
        GetMarshalSizeMax(
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags,
            DWORD *Size) override
        {
            HRESULT Status = EnsureMarshaler();
            if (SUCCEEDED(Status))
                Status = m_Marshaler.load()->GetMarshalSizeMax(Iid, Object, Context, ContextData, Flags, Size);
            return Status;
        }

        STDMETHODIMP
        MarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags) override
        {
            HRESULT Status = EnsureMarshaler();
            if (SUCCEEDED(Status))
                Status = m_Marshaler.load()->MarshalInterface(Stream, Iid, Object, Context, ContextData, Flags);
            return Status;
        }

        STDMETHODIMP
        UnmarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void **Object) override
        {
            UNREFERENCED_PARAMETER(Stream);
            UNREFERENCED_PARAMETER(Iid);
            UNREFERENCED_PARAMETER(Object);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ReleaseMarshalData(
            IStream *Stream) override
        {
            UNREFERENCED_PARAMETER(Stream);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        DisconnectObject(
            DWORD Reserved) override
        {
            UNREFERENCED_PARAMETER(Reserved);
            return E_NOTIMPL;
        }

    private:
        HRESULT
        EnsureMarshaler() noexcept
        {
            if (m_Marshaler.load())
                return S_OK;
            IMarshal *Created = nullptr;
            const HRESULT Status = RoGetBufferMarshaler(&Created);
            if (FAILED(Status))
                return Status;
            IMarshal *Expected = nullptr;
            if (!m_Marshaler.compare_exchange_strong(Expected, Created))
                Created->Release();
            return S_OK;
        }

        BYTE *m_Data;
        const UINT32 m_Capacity;
        std::atomic<UINT32> m_Length{ 0 };
        const bool m_Public;
        rt::ComPtr<IUnknown> m_Owner;
        std::atomic<IMarshal *> m_Marshaler{ nullptr };
    };
}

namespace
{
    /* Unmarshals what BufferMarshaler wrote into a new buffer of this process */
    class BufferProxy final : public IMarshal
    {
    public:
        BufferProxy() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~BufferProxy()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        HRESULT
        Initialize() noexcept
        {
            return CoCreateFreeThreadedMarshaler(static_cast<IMarshal *>(this), m_FreeThreaded.Put());
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IMarshal) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<IMarshal *>(this);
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
        GetUnmarshalClass(
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags,
            CLSID *Clsid) override
        {
            rt::ComPtr<IMarshal> Inner = m_FreeThreaded.TryAs<IMarshal>();
            if (!Inner)
                return E_OUTOFMEMORY;
            return Inner->GetUnmarshalClass(Iid, Object, Context, ContextData, Flags, Clsid);
        }

        STDMETHODIMP
        GetMarshalSizeMax(
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags,
            DWORD *Size) override
        {
            rt::ComPtr<IMarshal> Inner = m_FreeThreaded.TryAs<IMarshal>();
            if (!Inner)
                return E_OUTOFMEMORY;
            return Inner->GetMarshalSizeMax(Iid, Object, Context, ContextData, Flags, Size);
        }

        STDMETHODIMP
        MarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void *Object,
            DWORD Context,
            void *ContextData,
            DWORD Flags) override
        {
            rt::ComPtr<IMarshal> Inner = m_FreeThreaded.TryAs<IMarshal>();
            if (!Inner)
                return E_OUTOFMEMORY;
            return Inner->MarshalInterface(Stream, Iid, Object, Context, ContextData, Flags);
        }

        STDMETHODIMP
        UnmarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;

            UINT32 Capacity = 0, Length = 0;
            HRESULT Status = ReadAll(Stream, &Capacity, sizeof(Capacity));
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wss::IBuffer> Copy;
            Status = WtCreateBuffer(Capacity, false, Copy.Put());
            if (SUCCEEDED(Status))
                Status = ReadAll(Stream, &Length, sizeof(Length));
            if (FAILED(Status))
                return Status;
            if (Length > Capacity)
                return HRESULT_FROM_WIN32(RPC_X_BAD_STUB_DATA);

            BYTE *Data = nullptr;
            Status = Copy->put_Length(Length);
            if (SUCCEEDED(Status))
                Status = Copy.TryAs<IBufferByteAccess>()->Buffer(&Data);
            if (SUCCEEDED(Status))
                Status = ReadAll(Stream, Data, Length);
            if (SUCCEEDED(Status))
                Status = Copy->QueryInterface(Iid, Object);
            return Status;
        }

        STDMETHODIMP
        ReleaseMarshalData(
            IStream *Stream) override
        {
            UNREFERENCED_PARAMETER(Stream);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        DisconnectObject(
            DWORD Reserved) override
        {
            UNREFERENCED_PARAMETER(Reserved);
            return E_NOTIMPL;
        }

    private:
        static HRESULT
        ReadAll(
            IStream *Stream,
            void *Data,
            ULONG Size)
        {
            ULONG Read = 0;
            const HRESULT Status = Stream->Read(Data, Size, &Read);
            if (FAILED(Status))
                return Status;
            return Read == Size ? S_OK : E_FAIL;
        }

        std::atomic<ULONG> m_References{ 1 };
        rt::ComPtr<IUnknown> m_FreeThreaded;
    };

    class BufferProxyFactory final : public IClassFactory
    {
    public:
        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IClassFactory))
            {
                *Object = static_cast<IClassFactory *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        /* One static instance; it does not keep the module loaded */
        STDMETHODIMP_(ULONG) AddRef() override { return 2; }
        STDMETHODIMP_(ULONG) Release() override { return 1; }

        STDMETHODIMP
        CreateInstance(
            IUnknown *Outer,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;

            BufferProxy *Proxy = new (std::nothrow) BufferProxy();
            if (!Proxy)
                return E_OUTOFMEMORY;
            HRESULT Status = Proxy->Initialize();
            if (SUCCEEDED(Status))
                Status = Proxy->QueryInterface(Iid, Object);
            Proxy->Release();
            return Status;
        }

        STDMETHODIMP
        LockServer(
            BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }
    };

    BufferProxyFactory WtProxyFactory;

    class BufferFactory final : public rt::ActivationFactory<BufferFactory, wss::IBufferFactory, wss::IBufferStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.Buffer"; }

        STDMETHODIMP
        Create(
            UINT32 Capacity,
            wss::IBuffer **Value) override
        {
            if (!Value)
                return E_POINTER;
            return WtCreateBuffer(Capacity, true, Value);
        }

        STDMETHODIMP
        CreateCopyFromMemoryBuffer(
            wf::IMemoryBuffer *Input,
            wss::IBuffer **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Input)
                return E_POINTER;

            rt::ComPtr<wf::IMemoryBufferReference> Reference;
            rt::ComPtr<IMemoryBufferByteAccess> Access;
            BYTE *Source = nullptr;
            UINT32 Capacity = 0;
            HRESULT Status = Input->CreateReference(Reference.Put());
            if (SUCCEEDED(Status))
                Status = Reference.As(Access);
            if (SUCCEEDED(Status))
                Status = Access->GetBuffer(&Source, &Capacity);
            if (FAILED(Status))
                return Status;

            BYTE *Data = new (std::nothrow) BYTE[Capacity ? Capacity : 1];
            if (!Data)
                return E_OUTOFMEMORY;
            if (Capacity)
                memcpy(Data, Source, Capacity);
            ByteBuffer *Created = new (std::nothrow) ByteBuffer(Data, Capacity, true, nullptr);
            if (!Created)
                delete[] Data;
            return rt::MakeAs<wss::IBuffer>(Created, Value);
        }

        STDMETHODIMP
        CreateMemoryBufferOverIBuffer(
            wss::IBuffer *Input,
            wf::IMemoryBuffer **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Input)
                return E_POINTER;

            UINT32 Capacity = 0;
            rt::ComPtr<IBufferByteAccess> Access;
            HRESULT Status = Input->get_Capacity(&Capacity);
            if (SUCCEEDED(Status))
                Status = Input->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
            if (FAILED(Status))
                return Status;
            return WtCreateMemoryBuffer(Input, Value);
        }
    };
}

HRESULT
WtCreateBuffer(
    _In_ UINT32 Capacity,
    _In_ bool Public,
    _Outptr_ wss::IBuffer **Out) noexcept
{
    *Out = nullptr;
    BYTE *Data = new (std::nothrow) BYTE[Capacity ? Capacity : 1];
    if (!Data)
        return E_OUTOFMEMORY;
    ByteBuffer *Created = new (std::nothrow) ByteBuffer(Data, Capacity, Public, nullptr);
    if (!Created)
    {
        delete[] Data;
        return E_OUTOFMEMORY;
    }
    return rt::MakeAs<wss::IBuffer>(Created, Out);
}

HRESULT
WtCreateBufferOver(
    _In_ BYTE *Data,
    _In_ UINT32 Capacity,
    _In_ IUnknown *Owner,
    _Outptr_ wss::IBuffer **Out) noexcept
{
    *Out = nullptr;
    return rt::MakeAs<wss::IBuffer>(new (std::nothrow) ByteBuffer(Data, Capacity, false, Owner), Out);
}

HRESULT
WtBufferBytes(
    _In_ IUnknown *Object,
    _Outptr_ BYTE **Data,
    _Out_ UINT32 *Capacity,
    _Out_ UINT32 *Length) noexcept
{
    rt::ComPtr<wss::IBuffer> Buffer;
    rt::ComPtr<IBufferByteAccess> Access;
    HRESULT Status = Object->QueryInterface(__uuidof(wss::IBuffer), Buffer.PutVoid());
    if (SUCCEEDED(Status))
        Status = Buffer->get_Capacity(Capacity);
    if (SUCCEEDED(Status))
        Status = Buffer->get_Length(Length);
    if (SUCCEEDED(Status))
        Status = Buffer.As(Access);
    if (SUCCEEDED(Status))
        Status = Access->Buffer(Data);
    return Status;
}

HRESULT
WtCreateBufferFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<BufferFactory>(Factory);
}

IClassFactory *
WtBufferProxyClassFactory() noexcept
{
    return &WtProxyFactory;
}

extern "C"
HRESULT
WINAPI
RoGetBufferMarshaler(
    _Outptr_ IMarshal **Marshaler)
{
    if (!Marshaler)
        return E_POINTER;
    *Marshaler = nullptr;

    BufferMarshaler *Created = new (std::nothrow) BufferMarshaler();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->Initialize();
    if (SUCCEEDED(Status))
        Status = Created->QueryInterface(IID_IMarshal, reinterpret_cast<void **>(Marshaler));
    Created->Release();
    return Status;
}
