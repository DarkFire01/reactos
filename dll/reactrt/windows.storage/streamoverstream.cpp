/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Runtime streams over a classic IStream
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.storage.hpp"

namespace
{
    using ReadOperation = rt::AsyncOperation<WsReadOperation>;
    using WriteOperation = rt::AsyncOperation<WsWriteOperation>;
    using FlushOperation = rt::AsyncOperation<WsFlushOperation>;

    /*
     * An IStream shared by stream objects, with the lock that keeps a seek and the transfer after it
     * together. Closing it lets go of the IStream for everyone using it.
     */
    class StreamSlot
    {
    public:
        HRESULT
        Initialize(
            _In_ IStream *Stream) noexcept
        {
            return m_Stream.Set(Stream);
        }

        HRESULT
        Get(
            _Outptr_ IStream **Stream) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            *Stream = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            const HRESULT Status = m_Stream.Get(Stream);
            if (SUCCEEDED(Status) && !*Stream)
                return E_UNEXPECTED;
            return Status;
        }

        VOID
        Close() noexcept
        {
            WsAgile<IStream> Dropped;
            {
                std::scoped_lock Lock(m_Lock);
                m_Closed = true;
                std::swap(Dropped, m_Stream);
            }
        }

        std::mutex &Io() noexcept { return m_Io; }

    private:
        std::mutex m_Lock;
        std::mutex m_Io;
        WsAgile<IStream> m_Stream;
        bool m_Closed = false;
    };

    using SlotPointer = std::shared_ptr<StreamSlot>;

    HRESULT
    CreateSlot(
        _In_ IStream *Stream,
        _Out_ SlotPointer *Slot) noexcept
    {
        try
        {
            *Slot = std::make_shared<StreamSlot>();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return (*Slot)->Initialize(Stream);
    }

    /* Moves an IStream to an absolute position */
    HRESULT
    SeekTo(
        _In_ IStream *Stream,
        _In_ UINT64 Position) noexcept
    {
        LARGE_INTEGER Move;
        Move.QuadPart = static_cast<LONGLONG>(Position);
        return Stream->Seek(Move, STREAM_SEEK_SET, nullptr);
    }

    /* Ends an operation; one canceled meanwhile ends canceled whatever its work came to */
    template <class Operation, class Value>
    VOID
    Finish(
        _In_ Operation *Pending,
        _In_ HRESULT Status,
        _In_ Value Result)
    {
        wf::AsyncStatus Now = wf::AsyncStatus_Started;
        Pending->get_Status(&Now);
        if (Now == wf::AsyncStatus_Canceled)
            Pending->ReportCanceled();
        else if (FAILED(Status))
            Pending->Fail(Status);
        else
            Pending->Complete(Result);
    }

    /* Told when a read, write or flush a random access stream started on its sub-streams is done */
    class StreamOwner
    {
    public:
        virtual VOID ReadDone(HRESULT Status, UINT32 Count) noexcept = 0;
        virtual VOID WriteDone(HRESULT Status, UINT32 Count) noexcept = 0;
        virtual VOID FlushDone(HRESULT Status) noexcept = 0;

    protected:
        ~StreamOwner() = default;
    };

    /* Reads from its own position in the IStream, on the thread pool */
    class InputStreamOverStream final : public rt::Object<InputStreamOverStream, wss::IInputStream, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.InputStreamOverStream"; }

        InputStreamOverStream(
            SlotPointer Slot,
            UINT64 Position) noexcept : m_Slot(std::move(Slot)), m_Position(Position)
        {
        }

        STDMETHODIMP
        ReadAsync(
            wss::IBuffer *Buffer,
            UINT32 Count,
            wss::InputStreamOptions Options,
            WsReadOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Options);
            return StartRead(Buffer, Count, nullptr, nullptr, Operation);
        }

        STDMETHODIMP
        Close() override
        {
            m_Closed = true;
            m_Slot->Close();
            return S_OK;
        }

        HRESULT
        StartRead(
            _In_opt_ wss::IBuffer *Buffer,
            _In_ UINT32 Count,
            _In_opt_ StreamOwner *Owner,
            _In_opt_ IUnknown *OwnerObject,
            _Outptr_ WsReadOperation **Operation) noexcept
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            if (!Buffer)
                return E_POINTER;

            rt::ComPtr<ReadOperation> Read = rt::Make<ReadOperation>();
            if (!Read)
                return E_OUTOFMEMORY;

            rt::ComPtr<InputStreamOverStream> Self(this);
            rt::ComPtr<wss::IBuffer> Target(Buffer);
            rt::ComPtr<IUnknown> KeepOwner(OwnerObject);
            const HRESULT Status = WsQueue([Self, Read, Target, Count, Owner, KeepOwner]() {
                Self->RunRead(Read.Get(), Target.Get(), Count, Owner);
            });
            if (FAILED(Status))
                return Status;
            *Operation = Read.Detach();
            return S_OK;
        }

    private:
        VOID
        RunRead(
            _In_ ReadOperation *Read,
            _In_ wss::IBuffer *Target,
            _In_ UINT32 Count,
            _In_opt_ StreamOwner *Owner) noexcept
        {
            rt::ComPtr<IBufferByteAccess> Access;
            rt::ComPtr<IStream> Stream;
            BYTE *Data = nullptr;
            UINT32 Capacity = 0;
            ULONG Done = 0;

            HRESULT Status = Target->get_Capacity(&Capacity);
            if (SUCCEEDED(Status) && Capacity < Count)
                Status = E_INVALIDARG;
            if (SUCCEEDED(Status))
                Status = Target->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
            if (SUCCEEDED(Status))
                Status = Access->Buffer(&Data);
            if (SUCCEEDED(Status))
                Status = m_Slot->Get(Stream.Put());
            if (SUCCEEDED(Status))
            {
                std::scoped_lock Lock(m_Slot->Io());
                Status = SeekTo(Stream.Get(), m_Position);
                if (SUCCEEDED(Status))
                    Status = Stream->Read(Data, Count, &Done);
                if (SUCCEEDED(Status))
                {
                    m_Position += Done;
                    Target->put_Length(Done);
                }
            }

            if (Owner)
                Owner->ReadDone(Status, Done);
            Finish(Read, Status, Target);
        }

        SlotPointer m_Slot;
        std::atomic<bool> m_Closed{ false };
        UINT64 m_Position;
    };

    /* Writes at its own position in the IStream, on the thread pool; the position moves as each write is queued */
    class OutputStreamOverStream final : public rt::Object<OutputStreamOverStream, wss::IOutputStream, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.OutputStreamOverStream"; }

        OutputStreamOverStream(
            SlotPointer Slot,
            UINT64 Position) noexcept : m_Slot(std::move(Slot)), m_Position(Position)
        {
        }

        STDMETHODIMP
        WriteAsync(
            wss::IBuffer *Buffer,
            WsWriteOperation **Operation) override
        {
            return StartWrite(Buffer, nullptr, nullptr, Operation);
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            rt::ComPtr<WsFlushOperation> Flush;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = StartFlush(nullptr, nullptr, Flush.Put());
            if (FAILED(Status))
                return Status;
            *Operation = Flush.Detach();
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            m_Closed = true;
            m_Slot->Close();
            return S_OK;
        }

        HRESULT
        StartWrite(
            _In_opt_ wss::IBuffer *Buffer,
            _In_opt_ StreamOwner *Owner,
            _In_opt_ IUnknown *OwnerObject,
            _Outptr_ WsWriteOperation **Operation) noexcept
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            if (!Buffer)
                return E_POINTER;

            UINT32 Length = 0;
            HRESULT Status = Buffer->get_Length(&Length);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<WriteOperation> Write = rt::Make<WriteOperation>();
            if (!Write)
                return E_OUTOFMEMORY;

            std::scoped_lock Lock(m_Lock);
            const UINT64 Position = m_Position;
            rt::ComPtr<OutputStreamOverStream> Self(this);
            rt::ComPtr<wss::IBuffer> Source(Buffer);
            rt::ComPtr<IUnknown> KeepOwner(OwnerObject);
            Status = WsQueue([Self, Write, Source, Length, Position, Owner, KeepOwner]() {
                Self->RunWrite(Write.Get(), Source.Get(), Length, Position, Owner);
            });
            if (FAILED(Status))
                return Status;
            m_Position += Length;
            *Operation = Write.Detach();
            return S_OK;
        }

        HRESULT
        StartFlush(
            _In_opt_ StreamOwner *Owner,
            _In_opt_ IUnknown *OwnerObject,
            _Outptr_ WsFlushOperation **Operation) noexcept
        {
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;

            rt::ComPtr<FlushOperation> Flush = rt::Make<FlushOperation>();
            if (!Flush)
                return E_OUTOFMEMORY;

            rt::ComPtr<OutputStreamOverStream> Self(this);
            rt::ComPtr<IUnknown> KeepOwner(OwnerObject);
            const HRESULT Status = WsQueue([Self, Flush, Owner, KeepOwner]() {
                Self->RunFlush(Flush.Get(), Owner);
            });
            if (FAILED(Status))
                return Status;
            *Operation = Flush.Detach();
            return S_OK;
        }

    private:
        VOID
        RunWrite(
            _In_ WriteOperation *Write,
            _In_ wss::IBuffer *Source,
            _In_ UINT32 Length,
            _In_ UINT64 Position,
            _In_opt_ StreamOwner *Owner) noexcept
        {
            rt::ComPtr<IBufferByteAccess> Access;
            rt::ComPtr<IStream> Stream;
            BYTE *Data = nullptr;
            ULONG Done = 0;

            HRESULT Status = Source->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
            if (SUCCEEDED(Status))
                Status = Access->Buffer(&Data);
            if (SUCCEEDED(Status))
                Status = m_Slot->Get(Stream.Put());
            if (SUCCEEDED(Status))
            {
                std::scoped_lock Lock(m_Slot->Io());
                Status = SeekTo(Stream.Get(), Position);
                if (SUCCEEDED(Status))
                    Status = Stream->Write(Data, Length, &Done);
            }

            if (Owner)
                Owner->WriteDone(Status, Done);
            Finish(Write, Status, static_cast<UINT32>(Done));
        }

        VOID
        RunFlush(
            _In_ FlushOperation *Flush,
            _In_opt_ StreamOwner *Owner) noexcept
        {
            rt::ComPtr<IStream> Stream;

            HRESULT Status = m_Slot->Get(Stream.Put());
            if (SUCCEEDED(Status))
            {
                std::scoped_lock Lock(m_Slot->Io());
                Status = Stream->Commit(STGC_DEFAULT);
            }

            if (Owner)
                Owner->FlushDone(Status);
            Finish(Flush, Status, static_cast<boolean>(TRUE));
        }

        SlotPointer m_Slot;
        std::atomic<bool> m_Closed{ false };
        std::mutex m_Lock;
        UINT64 m_Position;
    };

    /*
     * A random access stream over an IStream. One read, write, flush or seek runs at a time; reads and
     * writes go through a cached sub-stream at the current position, which is dropped whenever the
     * position moves some other way.
     */
    class RandomAccessStreamOverStream final : public rt::Object<RandomAccessStreamOverStream, wss::IRandomAccessStream, wss::IInputStream,
                                                                 wss::IOutputStream, wf::IClosable, rt::Cloaked<IWsUnderlyingStream>>,
                                               public StreamOwner
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.RandomAccessStreamOverStream"; }

        HRESULT
        Initialize(
            _In_ IStream *Stream,
            _In_ ULONG Options) noexcept
        {
            STATSTG Info;

            m_Options = Options;
            HRESULT Status = CreateSlot(Stream, &m_Slot);
            if (FAILED(Status))
                return Status;

            ZeroMemory(&Info, sizeof(Info));
            Status = Stream->Stat(&Info, STATFLAG_NONAME);
            if (FAILED(Status))
                return Status;
            m_CanWrite = (Info.grfMode & STGM_READWRITE) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_Size(
            UINT64 *Value) override
        {
            rt::ComPtr<IStream> Stream;
            STATSTG Info;

            if (!Value)
                return E_POINTER;
            *Value = 0;
            if (m_Closed)
                return RO_E_CLOSED;

            HRESULT Status = m_Slot->Get(Stream.Put());
            if (FAILED(Status))
                return Status;
            ZeroMemory(&Info, sizeof(Info));
            Status = Stream->Stat(&Info, STATFLAG_NONAME);
            if (SUCCEEDED(Status))
                *Value = Info.cbSize.QuadPart;
            return Status;
        }

        STDMETHODIMP
        put_Size(
            UINT64 Value) override
        {
            rt::ComPtr<IStream> Stream;
            ULARGE_INTEGER Size;

            if (m_Closed)
                return RO_E_CLOSED;
            const HRESULT Status = m_Slot->Get(Stream.Put());
            if (FAILED(Status))
                return Status;
            Size.QuadPart = Value;
            return Stream->SetSize(Size);
        }

        STDMETHODIMP
        GetInputStreamAt(
            UINT64 Position,
            wss::IInputStream **Stream) override
        {
            SlotPointer Slot;

            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            const HRESULT Status = CloneSlot(&Slot);
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wss::IInputStream>(new (std::nothrow) InputStreamOverStream(std::move(Slot), Position), Stream);
        }

        STDMETHODIMP
        GetOutputStreamAt(
            UINT64 Position,
            wss::IOutputStream **Stream) override
        {
            SlotPointer Slot;

            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            const HRESULT Status = CloneSlot(&Slot);
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wss::IOutputStream>(new (std::nothrow) OutputStreamOverStream(std::move(Slot), Position), Stream);
        }

        STDMETHODIMP
        get_Position(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Position.load();
            return m_Closed ? RO_E_CLOSED : S_OK;
        }

        STDMETHODIMP
        Seek(
            UINT64 Position) override
        {
            if (m_Closed)
                return RO_E_CLOSED;
            if (!TakeBusy())
                return E_CHANGED_STATE;

            if (m_Position.load() != Position)
            {
                rt::ComPtr<InputStreamOverStream> Reader;
                rt::ComPtr<OutputStreamOverStream> Writer;
                std::scoped_lock Lock(m_Lock);
                std::swap(Reader, m_Reader);
                std::swap(Writer, m_Writer);
                m_Position = Position;
            }
            m_Busy = false;
            return S_OK;
        }

        /* A new random access stream over a clone of the IStream, starting at the beginning */
        STDMETHODIMP
        CloneStream(
            wss::IRandomAccessStream **Stream) override
        {
            rt::ComPtr<IStream> Source;
            rt::ComPtr<IStream> Copy;

            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;

            HRESULT Status = m_Slot->Get(Source.Put());
            if (SUCCEEDED(Status))
                Status = Source->Clone(Copy.Put());
            if (FAILED(Status))
                return Status;
            return WsCreateRandomAccessStreamOverStream(Copy.Get(), m_Options, __uuidof(wss::IRandomAccessStream), reinterpret_cast<void **>(Stream));
        }

        STDMETHODIMP
        get_CanRead(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        get_CanWrite(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_CanWrite ? TRUE : FALSE;
            return S_OK;
        }

        STDMETHODIMP
        ReadAsync(
            wss::IBuffer *Buffer,
            UINT32 Count,
            wss::InputStreamOptions Options,
            WsReadOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Options);
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            if (!TakeBusy())
                return E_CHANGED_STATE;

            rt::ComPtr<OutputStreamOverStream> Writer;
            rt::ComPtr<InputStreamOverStream> Reader;
            {
                std::scoped_lock Lock(m_Lock);
                std::swap(Writer, m_Writer);
            }
            HRESULT Status = CachedReader(&Reader);
            if (SUCCEEDED(Status))
                Status = Reader->StartRead(Buffer, Count, this, Identity(), Operation);
            if (FAILED(Status))
                m_Busy = false;
            return Status;
        }

        STDMETHODIMP
        WriteAsync(
            wss::IBuffer *Buffer,
            WsWriteOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            if (!TakeBusy())
                return E_CHANGED_STATE;
            if (!Buffer)
            {
                m_Busy = false;
                return E_POINTER;
            }

            rt::ComPtr<InputStreamOverStream> Reader;
            rt::ComPtr<OutputStreamOverStream> Writer;
            {
                std::scoped_lock Lock(m_Lock);
                std::swap(Reader, m_Reader);
            }
            HRESULT Status = CachedWriter(&Writer);
            if (SUCCEEDED(Status))
                Status = Writer->StartWrite(Buffer, this, Identity(), Operation);
            if (FAILED(Status))
                m_Busy = false;
            return Status;
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;
            if (!TakeBusy())
                return E_CHANGED_STATE;

            rt::ComPtr<OutputStreamOverStream> Writer;
            rt::ComPtr<WsFlushOperation> Flush;
            HRESULT Status = CachedWriter(&Writer);
            if (SUCCEEDED(Status))
                Status = Writer->StartFlush(this, Identity(), Flush.Put());
            if (FAILED(Status))
            {
                m_Busy = false;
                return Status;
            }
            *Operation = Flush.Detach();
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<InputStreamOverStream> Reader;
            rt::ComPtr<OutputStreamOverStream> Writer;

            m_Slot->Close();
            m_Closed = true;
            std::scoped_lock Lock(m_Lock);
            std::swap(Reader, m_Reader);
            std::swap(Writer, m_Writer);
            return S_OK;
        }

        STDMETHODIMP
        GetStream(
            IStream **Stream) override
        {
            if (!Stream)
                return E_POINTER;
            return m_Slot->Get(Stream);
        }

        VOID
        ReadDone(
            HRESULT Status,
            UINT32 Count) noexcept override
        {
            if (FAILED(Status))
            {
                rt::ComPtr<InputStreamOverStream> Reader;
                std::scoped_lock Lock(m_Lock);
                std::swap(Reader, m_Reader);
            }
            else
            {
                m_Position += Count;
            }
            m_Busy = false;
        }

        VOID
        WriteDone(
            HRESULT Status,
            UINT32 Count) noexcept override
        {
            if (FAILED(Status))
            {
                rt::ComPtr<OutputStreamOverStream> Writer;
                std::scoped_lock Lock(m_Lock);
                std::swap(Writer, m_Writer);
            }
            else
            {
                m_Position += Count;
            }
            m_Busy = false;
        }

        VOID
        FlushDone(
            HRESULT Status) noexcept override
        {
            UNREFERENCED_PARAMETER(Status);
            m_Busy = false;
        }

    private:
        bool
        TakeBusy() noexcept
        {
            bool Expected = false;
            return m_Busy.compare_exchange_strong(Expected, true);
        }

        /* A slot of its own over a clone of the IStream, for a sub-stream that outlives this one's position */
        HRESULT
        CloneSlot(
            _Out_ SlotPointer *Slot) noexcept
        {
            rt::ComPtr<IStream> Source;
            rt::ComPtr<IStream> Copy;

            if (m_Closed)
                return RO_E_CLOSED;
            HRESULT Status = m_Slot->Get(Source.Put());
            if (SUCCEEDED(Status))
                Status = Source->Clone(Copy.Put());
            if (SUCCEEDED(Status))
                Status = CreateSlot(Copy.Get(), Slot);
            return Status;
        }

        HRESULT
        CachedReader(
            _Out_ rt::ComPtr<InputStreamOverStream> *Reader) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_Reader)
                m_Reader = rt::Make<InputStreamOverStream>(m_Slot, m_Position.load());
            *Reader = m_Reader;
            return m_Reader ? S_OK : E_OUTOFMEMORY;
        }

        HRESULT
        CachedWriter(
            _Out_ rt::ComPtr<OutputStreamOverStream> *Writer) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_Writer)
                m_Writer = rt::Make<OutputStreamOverStream>(m_Slot, m_Position.load());
            *Writer = m_Writer;
            return m_Writer ? S_OK : E_OUTOFMEMORY;
        }

        SlotPointer m_Slot;
        ULONG m_Options = 0;
        bool m_CanWrite = false;
        std::atomic<UINT64> m_Position{ 0 };
        std::atomic<bool> m_Busy{ false };
        std::atomic<bool> m_Closed{ false };
        std::mutex m_Lock;
        rt::ComPtr<InputStreamOverStream> m_Reader;
        rt::ComPtr<OutputStreamOverStream> m_Writer;
    };
}

HRESULT
WsCreateRandomAccessStreamOverStream(
    _In_ IStream *Stream,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    if (!Stream)
        return E_INVALIDARG;

    rt::ComPtr<RandomAccessStreamOverStream> Created = rt::Make<RandomAccessStreamOverStream>();
    if (!Created)
        return E_OUTOFMEMORY;
    const HRESULT Status = Created->Initialize(Stream, Options);
    if (FAILED(Status))
        return Status;
    return Created->QueryInterface(Iid, Object);
}

/* BSOS_PREFERDESTINATIONSTREAM needs a private interface on the IStream; without one it acts as the default */
extern "C"
HRESULT
WINAPI
CreateRandomAccessStreamOverStream(
    _In_ IStream *Stream,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return WsCreateRandomAccessStreamOverStream(Stream, Options, Iid, Object);
}
