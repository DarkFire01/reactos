/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A classic IStream over a Windows Runtime random access stream
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.storage.hpp"

namespace
{
    /* Each call seeks the random access stream to this stream's position and blocks until the transfer is done */
    class StreamOverRandomAccessStream final : public IStream
    {
    public:
        explicit StreamOverRandomAccessStream(
            wss::IRandomAccessStream *Stream) noexcept : m_Stream(Stream)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~StreamOverRandomAccessStream()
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
            rt::ComPtr<wss::IInputStream> Input;
            UINT32 Done = 0;

            if (Read)
                *Read = 0;
            HRESULT Status = m_Stream->Seek(m_Position.load());
            if (SUCCEEDED(Status))
                Status = m_Stream.As(Input);
            if (SUCCEEDED(Status))
                Status = WsSyncRead(Input.Get(), static_cast<BYTE *>(Data), Count, &Done);
            if (SUCCEEDED(Status))
            {
                if (Read)
                    *Read = Done;
                m_Position += Done;
            }
            return Status;
        }

        STDMETHODIMP
        Write(
            const void *Data,
            ULONG Count,
            ULONG *Written) override
        {
            rt::ComPtr<wss::IOutputStream> Output;
            UINT32 Done = 0;

            if (Written)
                *Written = 0;
            HRESULT Status = m_Stream->Seek(m_Position.load());
            if (SUCCEEDED(Status))
                Status = m_Stream.As(Output);
            if (SUCCEEDED(Status))
                Status = WsSyncWrite(Output.Get(), static_cast<const BYTE *>(Data), Count, &Done);
            if (SUCCEEDED(Status))
            {
                if (Written)
                    *Written = Done;
                m_Position += Done;
            }
            return Status;
        }

        /* Only moves this stream's own position; the end is the random access stream's size */
        STDMETHODIMP
        Seek(
            LARGE_INTEGER Move,
            DWORD Origin,
            ULARGE_INTEGER *NewPosition) override
        {
            UINT64 Target;

            if (NewPosition)
                NewPosition->QuadPart = 0;
            switch (Origin)
            {
                case STREAM_SEEK_SET:
                    Target = static_cast<UINT64>(Move.QuadPart);
                    break;
                case STREAM_SEEK_CUR:
                    Target = m_Position.load() + static_cast<UINT64>(Move.QuadPart);
                    break;
                case STREAM_SEEK_END:
                {
                    UINT64 Size = 0;
                    const HRESULT Status = m_Stream->get_Size(&Size);
                    if (FAILED(Status))
                        return Status;
                    Target = Size + static_cast<UINT64>(Move.QuadPart);
                    break;
                }
                default:
                    return E_INVALIDARG;
            }
            m_Position = Target;
            if (NewPosition)
                NewPosition->QuadPart = Target;
            return S_OK;
        }

        STDMETHODIMP
        SetSize(
            ULARGE_INTEGER NewSize) override
        {
            return m_Stream->put_Size(NewSize.QuadPart);
        }

        /* Copies in 64 KB pieces through this stream's own Read */
        STDMETHODIMP
        CopyTo(
            IStream *Target,
            ULARGE_INTEGER Count,
            ULARGE_INTEGER *Read,
            ULARGE_INTEGER *Written) override
        {
            constexpr ULONG Chunk = 0x10000;
            UINT64 Remaining = Count.QuadPart;
            HRESULT Status = S_OK;

            if (Read)
                Read->QuadPart = 0;
            if (Written)
                Written->QuadPart = 0;
            if (!Target)
                return E_POINTER;

            BYTE *Buffer = static_cast<BYTE *>(LocalAlloc(LPTR, Chunk));
            if (!Buffer)
                return E_OUTOFMEMORY;

            while (Remaining)
            {
                ULONG Got = 0;
                Status = this->Read(Buffer, Remaining < Chunk ? static_cast<ULONG>(Remaining) : Chunk, &Got);
                if (FAILED(Status) || !Got)
                    break;
                if (Read)
                    Read->QuadPart += Got;
                Remaining -= Got;

                for (ULONG Offset = 0; Offset < Got;)
                {
                    ULONG Put = 0;
                    Status = Target->Write(Buffer + Offset, Got - Offset, &Put);
                    if (FAILED(Status) || !Put)
                        break;
                    Offset += Put;
                    if (Written)
                        Written->QuadPart += Put;
                }
                if (FAILED(Status))
                    break;
            }
            LocalFree(Buffer);
            return Status == S_FALSE ? S_OK : Status;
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
            UINT64 Size = 0;

            UNREFERENCED_PARAMETER(Flags);
            if (!Info)
                return E_POINTER;
            ZeroMemory(Info, sizeof(*Info));
            Info->type = STGTY_STREAM;
            const HRESULT Status = m_Stream->get_Size(&Size);
            if (FAILED(Status))
                return Status;
            Info->cbSize.QuadPart = Size;

            /* A stream of ours over a file reports how it was opened and the file's times */
            rt::ComPtr<IWsUnderlyingStream> Underlying;
            rt::ComPtr<IStream> Inner;
            STATSTG Opened;
            if (SUCCEEDED(m_Stream->QueryInterface(IID_PPV_ARGS(Underlying.Put()))) && SUCCEEDED(Underlying->GetStream(Inner.Put())) && Inner)
            {
                ZeroMemory(&Opened, sizeof(Opened));
                if (SUCCEEDED(Inner->Stat(&Opened, STATFLAG_NONAME)))
                {
                    Info->grfMode = (Opened.grfMode & (STGM_WRITE | STGM_READWRITE)) ? (STGM_READWRITE | STGM_SHARE_DENY_WRITE) : STGM_SHARE_DENY_NONE;
                    Info->mtime = Opened.mtime;
                    Info->ctime = Opened.ctime;
                    Info->atime = Opened.atime;
                }
            }
            return S_OK;
        }

        /* Windows does not clone these either */
        STDMETHODIMP
        Clone(
            IStream **Stream) override
        {
            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            return E_NOTIMPL;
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
        rt::ComPtr<wss::IRandomAccessStream> m_Stream;
        std::atomic<UINT64> m_Position{ 0 };
    };
}

HRESULT
WsCreateStreamOverRandomAccessStream(
    _In_ IUnknown *Object,
    _In_ REFIID Iid,
    _Outptr_ void **Stream) noexcept
{
    rt::ComPtr<IWsUnderlyingStream> Underlying;
    rt::ComPtr<wss::IRandomAccessStream> RandomAccess;
    HRESULT Status;

    if (!Stream)
        return E_POINTER;
    *Stream = nullptr;
    if (!Object)
        return E_INVALIDARG;

    /* A stream built over an IStream hands back that IStream, rewound */
    if (SUCCEEDED(Object->QueryInterface(__uuidof(IWsUnderlyingStream), Underlying.PutVoid())))
    {
        rt::ComPtr<IStream> Inner;
        LARGE_INTEGER Start = {};
        Status = Underlying->GetStream(Inner.Put());
        if (SUCCEEDED(Status) && !Inner)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = Inner->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (SUCCEEDED(Status))
            Status = Inner->QueryInterface(Iid, Stream);
        if (SUCCEEDED(Status))
            return Status;
    }

    Status = Object->QueryInterface(__uuidof(wss::IRandomAccessStream), RandomAccess.PutVoid());
    if (FAILED(Status))
        return Status;

    StreamOverRandomAccessStream *Created = new (std::nothrow) StreamOverRandomAccessStream(RandomAccess.Get());
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->QueryInterface(Iid, Stream);
    Created->Release();
    return Status;
}

extern "C"
HRESULT
WINAPI
CreateStreamOverRandomAccessStream(
    _In_ IUnknown *Object,
    _In_ REFIID Iid,
    _Outptr_ void **Stream)
{
    return WsCreateStreamOverRandomAccessStream(Object, Iid, Stream);
}
