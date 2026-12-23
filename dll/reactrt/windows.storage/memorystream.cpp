/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Streams.InMemoryRandomAccessStream and the memory IStream under it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.storage.hpp"

namespace
{
    /* Bytes shared by a memory stream and its clones; each stream keeps its own position */
    struct MemoryBytes
    {
        std::recursive_mutex Lock;
        BYTE *Data = nullptr;
        UINT32 Capacity = 0;
        UINT32 Size = 0;

        ~MemoryBytes()
        {
            if (Data)
                LocalFree(Data);
        }

        /* Makes room for at least Wanted bytes; new memory reads as zero */
        HRESULT
        Grow(
            UINT32 Wanted) noexcept
        {
            if (Wanted <= Capacity)
                return S_OK;

            HLOCAL Grown = Data ? LocalReAlloc(Data, Wanted, LMEM_MOVEABLE | LMEM_ZEROINIT) : LocalAlloc(LPTR, Wanted);
            if (!Grown)
                return STG_E_INSUFFICIENTMEMORY;
            Data = static_cast<BYTE *>(Grown);
            Capacity = Wanted;
            return S_OK;
        }
    };

    /* A free threaded IStream over growable memory, with 32-bit sizes and positions */
    class MemoryStream final : public IStream
    {
    public:
        explicit MemoryStream(
            std::shared_ptr<MemoryBytes> Bytes,
            UINT32 Position = 0) noexcept : m_Bytes(std::move(Bytes)), m_Position(Position)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~MemoryStream()
        {
            if (IUnknown *Marshaler = m_Marshaler.load())
                Marshaler->Release();
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;

            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_ISequentialStream) || IsEqualIID(Iid, IID_IStream) ||
                IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<IStream *>(this);
                AddRef();
                return S_OK;
            }
            if (IsEqualIID(Iid, IID_IMarshal))
                return QueryMarshaler(Iid, Object);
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
        Read(
            void *Data,
            ULONG Count,
            ULONG *Read) override
        {
            std::scoped_lock Lock(m_Lock, m_Bytes->Lock);
            HRESULT Status = S_OK;
            ULONG Copied = 0;

            if (Count && m_Position >= m_Bytes->Size)
            {
                Status = S_FALSE;
            }
            else if (Count)
            {
                Copied = m_Bytes->Size - m_Position;
                if (Copied > Count)
                    Copied = Count;
                memcpy(Data, m_Bytes->Data + m_Position, Copied);
                m_Position += Copied;
            }
            if (Read)
                *Read = Copied;
            return Status;
        }

        STDMETHODIMP
        Write(
            const void *Data,
            ULONG Count,
            ULONG *Written) override
        {
            std::scoped_lock Lock(m_Lock, m_Bytes->Lock);
            MemoryBytes &Bytes = *m_Bytes;

            if (Written)
                *Written = 0;
            if (!Count)
                return S_OK;

            const UINT32 End = m_Position + Count;
            if (End < m_Position)
                return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);

            /* Grows by doubling with at least a page of slack, then settles for the slack alone */
            if (End > Bytes.Capacity)
            {
                const UINT32 Slack = End + 4096 < End ? End : End + 4096;
                const UINT32 Doubled = static_cast<UINT64>(End) * 2 > UINT32_MAX ? End : End * 2;
                const UINT32 Wanted = Doubled > Slack ? Doubled : Slack;
                HRESULT Status = Bytes.Grow(Wanted);
                if (FAILED(Status) && Wanted > Slack)
                    Status = Bytes.Grow(Slack);
                if (FAILED(Status))
                    return Status;
            }

            if (m_Position > Bytes.Size)
                memset(Bytes.Data + Bytes.Size, 0, m_Position - Bytes.Size);
            memcpy(Bytes.Data + m_Position, Data, Count);
            m_Position = End;
            if (End > Bytes.Size)
                Bytes.Size = End;
            if (Written)
                *Written = Count;
            return S_OK;
        }

        /* Offsets are taken as 32-bit values, and a position below zero is refused */
        STDMETHODIMP
        Seek(
            LARGE_INTEGER Move,
            DWORD Origin,
            ULARGE_INTEGER *NewPosition) override
        {
            std::scoped_lock Lock(m_Lock, m_Bytes->Lock);
            UINT32 Base;

            switch (Origin)
            {
                case STREAM_SEEK_SET:
                    Base = 0;
                    break;
                case STREAM_SEEK_CUR:
                    Base = m_Position;
                    break;
                case STREAM_SEEK_END:
                    Base = m_Bytes->Size;
                    break;
                default:
                    return STG_E_INVALIDPARAMETER;
            }

            const UINT32 Target = Base + Move.LowPart;
            if (static_cast<LONG>(Target) < 0)
                return STG_E_INVALIDFUNCTION;
            m_Position = Target;
            if (NewPosition)
                NewPosition->QuadPart = Target;
            return S_OK;
        }

        STDMETHODIMP
        SetSize(
            ULARGE_INTEGER NewSize) override
        {
            std::scoped_lock Lock(m_Lock, m_Bytes->Lock);
            MemoryBytes &Bytes = *m_Bytes;
            const UINT32 Size = NewSize.LowPart;

            if (Size > Bytes.Size)
            {
                const HRESULT Status = Bytes.Grow(Size);
                if (FAILED(Status))
                    return Status;
                memset(Bytes.Data + Bytes.Size, 0, Bytes.Capacity - Bytes.Size);
            }
            Bytes.Size = Size;
            return S_OK;
        }

        /* Hands everything from the position on to Target in one write, holding the bytes meanwhile */
        STDMETHODIMP
        CopyTo(
            IStream *Target,
            ULARGE_INTEGER Count,
            ULARGE_INTEGER *Read,
            ULARGE_INTEGER *Written) override
        {
            std::scoped_lock Lock(m_Lock, m_Bytes->Lock);
            ULONG Available = m_Position < m_Bytes->Size ? m_Bytes->Size - m_Position : 0;
            ULONG Done = 0;
            HRESULT Status = S_OK;

            if (Count.HighPart == 0 && Count.LowPart < Available)
                Available = Count.LowPart;
            if (Available)
            {
                if (!Target)
                    return E_POINTER;
                Status = Target->Write(m_Bytes->Data + m_Position, Available, &Done);
                m_Position += Available;
            }
            if (Read)
                Read->QuadPart = Available;
            if (Written)
                Written->QuadPart = Done;
            return Status;
        }

        STDMETHODIMP
        Commit(
            DWORD Flags) override
        {
            UNREFERENCED_PARAMETER(Flags);
            return S_OK;
        }

        STDMETHODIMP Revert() override { return E_NOTIMPL; }

        STDMETHODIMP
        LockRegion(
            ULARGE_INTEGER Offset,
            ULARGE_INTEGER Count,
            DWORD Type) override
        {
            UNREFERENCED_PARAMETER(Offset);
            UNREFERENCED_PARAMETER(Count);
            UNREFERENCED_PARAMETER(Type);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        UnlockRegion(
            ULARGE_INTEGER Offset,
            ULARGE_INTEGER Count,
            DWORD Type) override
        {
            UNREFERENCED_PARAMETER(Offset);
            UNREFERENCED_PARAMETER(Count);
            UNREFERENCED_PARAMETER(Type);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        Stat(
            STATSTG *Info,
            DWORD Flags) override
        {
            UNREFERENCED_PARAMETER(Flags);
            if (!Info)
                return E_POINTER;

            std::scoped_lock Lock(m_Lock, m_Bytes->Lock);
            ZeroMemory(Info, sizeof(*Info));
            Info->type = STGTY_STREAM;
            Info->cbSize.QuadPart = m_Bytes->Size;
            Info->grfMode = STGM_READWRITE;
            return S_OK;
        }

        /* The clone shares the bytes and starts where this stream is */
        STDMETHODIMP
        Clone(
            IStream **Stream) override
        {
            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;

            std::scoped_lock Lock(m_Lock);
            MemoryStream *Copy = new (std::nothrow) MemoryStream(m_Bytes, m_Position);
            if (!Copy)
                return E_OUTOFMEMORY;
            *Stream = Copy;
            return S_OK;
        }

    private:
        HRESULT
        QueryMarshaler(
            REFIID Iid,
            void **Object) noexcept
        {
            IUnknown *Marshaler = m_Marshaler.load();

            if (!Marshaler)
            {
                IUnknown *Created;
                const HRESULT Status = CoCreateFreeThreadedMarshaler(static_cast<IStream *>(this), &Created);
                if (FAILED(Status))
                    return Status;
                if (m_Marshaler.compare_exchange_strong(Marshaler, Created))
                    Marshaler = Created;
                else
                    Created->Release();
            }
            return Marshaler->QueryInterface(Iid, Object);
        }

        std::atomic<ULONG> m_References{ 1 };
        std::atomic<IUnknown *> m_Marshaler{ nullptr };
        std::shared_ptr<MemoryBytes> m_Bytes;
        std::recursive_mutex m_Lock;
        UINT32 m_Position;
    };

    /* A random access stream over a new memory stream, passing every call on to it */
    class InMemoryRandomAccessStream final : public rt::Object<InMemoryRandomAccessStream, wss::IRandomAccessStream, wf::IClosable, wss::IInputStream,
                                                               wss::IOutputStream, rt::Cloaked<IWsUnderlyingStream>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.InMemoryRandomAccessStream"; }

        HRESULT
        Initialize() noexcept
        {
            rt::ComPtr<IStream> Memory;
            HRESULT Status = WsCreateMemoryStream(Memory.Put());
            if (SUCCEEDED(Status))
                Status = WsCreateRandomAccessStreamOverStream(Memory.Get(), 0, __uuidof(wss::IRandomAccessStream), m_Inner.PutVoid());
            return Status;
        }

        STDMETHODIMP get_Size(UINT64 *Value) override { return m_Inner->get_Size(Value); }
        STDMETHODIMP put_Size(UINT64 Value) override { return m_Inner->put_Size(Value); }

        STDMETHODIMP
        GetInputStreamAt(
            UINT64 Position,
            wss::IInputStream **Stream) override
        {
            return m_Inner->GetInputStreamAt(Position, Stream);
        }

        STDMETHODIMP
        GetOutputStreamAt(
            UINT64 Position,
            wss::IOutputStream **Stream) override
        {
            return m_Inner->GetOutputStreamAt(Position, Stream);
        }

        STDMETHODIMP get_Position(UINT64 *Value) override { return m_Inner->get_Position(Value); }
        STDMETHODIMP Seek(UINT64 Position) override { return m_Inner->Seek(Position); }
        STDMETHODIMP CloneStream(wss::IRandomAccessStream **Stream) override { return m_Inner->CloneStream(Stream); }
        STDMETHODIMP get_CanRead(boolean *Value) override { return m_Inner->get_CanRead(Value); }
        STDMETHODIMP get_CanWrite(boolean *Value) override { return m_Inner->get_CanWrite(Value); }

        STDMETHODIMP
        ReadAsync(
            wss::IBuffer *Buffer,
            UINT32 Count,
            wss::InputStreamOptions Options,
            WsReadOperation **Operation) override
        {
            rt::ComPtr<wss::IInputStream> Input;
            const HRESULT Status = m_Inner.As(Input);
            if (FAILED(Status))
                return Status;
            return Input->ReadAsync(Buffer, Count, Options, Operation);
        }

        STDMETHODIMP
        WriteAsync(
            wss::IBuffer *Buffer,
            WsWriteOperation **Operation) override
        {
            rt::ComPtr<wss::IOutputStream> Output;
            const HRESULT Status = m_Inner.As(Output);
            if (FAILED(Status))
                return Status;
            return Output->WriteAsync(Buffer, Operation);
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            rt::ComPtr<wss::IOutputStream> Output;
            const HRESULT Status = m_Inner.As(Output);
            if (FAILED(Status))
                return Status;
            return Output->FlushAsync(Operation);
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Closable;
            const HRESULT Status = m_Inner.As(Closable);
            if (FAILED(Status))
                return Status;
            return Closable->Close();
        }

        STDMETHODIMP
        GetStream(
            IStream **Stream) override
        {
            rt::ComPtr<IWsUnderlyingStream> Underlying;
            const HRESULT Status = m_Inner.As(Underlying);
            if (FAILED(Status))
                return Status;
            return Underlying->GetStream(Stream);
        }

    private:
        rt::ComPtr<wss::IRandomAccessStream> m_Inner;
    };

    class InMemoryStreamFactory final : public rt::ActivationFactory<InMemoryStreamFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.InMemoryRandomAccessStream"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<InMemoryRandomAccessStream> Stream = rt::Make<InMemoryRandomAccessStream>();
            if (!Stream)
                return E_OUTOFMEMORY;
            const HRESULT Status = Stream->Initialize();
            if (FAILED(Status))
                return Status;
            *Instance = Stream.Detach()->Identity();
            return S_OK;
        }
    };
}

HRESULT
WsCreateMemoryStream(
    _Outptr_ IStream **Stream) noexcept
{
    if (!Stream)
        return E_POINTER;
    *Stream = nullptr;

    std::shared_ptr<MemoryBytes> Bytes;
    try
    {
        Bytes = std::make_shared<MemoryBytes>();
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    MemoryStream *Created = new (std::nothrow) MemoryStream(std::move(Bytes));
    if (!Created)
        return E_OUTOFMEMORY;
    *Stream = Created;
    return S_OK;
}

HRESULT
WsCreateInMemoryStreamFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<InMemoryStreamFactory>(Factory);
}
