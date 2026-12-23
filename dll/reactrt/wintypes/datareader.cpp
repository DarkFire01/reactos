/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Streams.DataReader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bytestore.hpp"

namespace wss = ABI::Windows::Storage::Streams;
namespace wf = ABI::Windows::Foundation;
using Windows::Storage::Streams::IBufferByteAccess;

using WtReadOperation = wf::IAsyncOperationWithProgress<wss::IBuffer *, UINT32>;

template <>
struct rt::InterfaceName<WtReadOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>";
};

namespace
{
    using LoadOperation = rt::AsyncOperation<wf::IAsyncOperation<UINT32>>;
    using ReadOperation = rt::AsyncOperation<WtReadOperation>;
    using ReadHandler = wf::IAsyncOperationWithProgressCompletedHandler<wss::IBuffer *, UINT32>;

    /* Where a finished read left its bytes: the memory and how many */
    HRESULT
    ReadResult(
        wss::IBuffer *Result,
        BYTE **Data,
        UINT32 *Length)
    {
        rt::ComPtr<IBufferByteAccess> Access;
        HRESULT Status = Result->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
        if (SUCCEEDED(Status))
            Status = Result->get_Length(Length);
        if (SUCCEEDED(Status))
            Status = Access->Buffer(Data);
        return Status;
    }

    /*
     * The stream DetachStream hands back when the reader still holds unread bytes: those bytes come out
     * first, then reads go on to the original stream.
     */
    class UnreadInputStream final : public rt::Object<UnreadInputStream, wss::IInputStream, IUnreadInputStream, wf::IClosable>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IInputStream"; }

        explicit UnreadInputStream(
            wss::IInputStream *Inner) noexcept : m_Inner(Inner)
        {
        }

        ~UnreadInputStream()
        {
            Close();
        }

        bool Agile() const noexcept { return false; }

        STDMETHODIMP
        ReadAsync(
            wss::IBuffer *Buffer,
            UINT32 Count,
            wss::InputStreamOptions Options,
            WtReadOperation **Operation) override
        {
            if (!Buffer || !Operation)
                return E_POINTER;
            *Operation = nullptr;

            WtByteStore Saved;
            rt::ComPtr<wss::IInputStream> Inner;
            {
                std::scoped_lock Lock(m_Lock);
                if (!m_Inner)
                    return RO_E_CLOSED;
                Saved = m_Saved;
                Inner = m_Inner;
            }

            rt::ComPtr<ReadOperation> Read = rt::Make<ReadOperation>();
            if (!Read)
                return E_OUTOFMEMORY;

            BYTE *Target = nullptr;
            UINT32 Capacity = 0;
            rt::ComPtr<IBufferByteAccess> Access;
            HRESULT Status = Buffer->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
            if (SUCCEEDED(Status))
                Status = Access->Buffer(&Target);
            if (SUCCEEDED(Status))
                Status = Buffer->get_Capacity(&Capacity);
            if (FAILED(Status))
                return Status;

            /* Saved bytes first */
            const UINT32 Given = Saved.Live() < Count ? Saved.Live() : Count;
            if (Given)
                memcpy(Target, Saved.Data + Saved.Position, Given);
            Saved.Position += Given;
            if (!Saved.Live())
                Saved.Clear();
            {
                std::scoped_lock Lock(m_Lock);
                m_Saved = Saved;
            }
            UINT32 Remaining = Count - Given;
            if (Options & wss::InputStreamOptions_Partial)
                Remaining = 0;

            if (!Remaining)
            {
                Buffer->put_Length(Given);
                Read->Complete(Buffer);
                *Operation = Read.Detach();
                return S_OK;
            }

            rt::ComPtr<wss::IBuffer> Window;
            if (Given)
                Status = WtCreateBufferOver(Target + Given, Capacity - Given, Buffer, Window.Put());
            else
                Window = Buffer;
            if (FAILED(Status))
                return Status;

            rt::ComPtr<WtReadOperation> Next;
            Status = Inner->ReadAsync(Window.Get(), Remaining, Options, Next.Put());
            if (SUCCEEDED(Status) && !Next)
                Status = E_UNEXPECTED;
            if (FAILED(Status))
                return Status;

            Read->SetInner(Next.Get());
            rt::ComPtr<wss::IBuffer> Caller(Buffer);
            auto Done = rt::MakeDelegate<ReadHandler>(
                [Read, Caller, Window, Given, Target](WtReadOperation *Finished, wf::AsyncStatus Outcome) -> HRESULT {
                    if (Outcome == wf::AsyncStatus_Canceled)
                    {
                        Read->ReportCanceled();
                        return S_OK;
                    }
                    rt::ComPtr<wss::IBuffer> Result;
                    HRESULT Status = Finished->GetResults(Result.Put());
                    if (FAILED(Status))
                    {
                        Read->Fail(Status);
                        return S_OK;
                    }
                    if (!Given)
                    {
                        Read->Complete(Result.Get());
                        return S_OK;
                    }

                    BYTE *Data = nullptr;
                    UINT32 Length = 0;
                    Status = Result ? ReadResult(Result.Get(), &Data, &Length) : E_POINTER;
                    if (SUCCEEDED(Status) && Data != Target + Given)
                        memcpy(Target + Given, Data, Length);
                    if (SUCCEEDED(Status))
                        Status = Caller->put_Length(Given + Length);
                    if (FAILED(Status))
                        Read->Fail(Status);
                    else
                        Read->Complete(Caller.Get());
                    return S_OK;
                });
            if (!Done)
                return E_OUTOFMEMORY;
            Next->put_Completed(Done.Get());
            *Operation = Read.Detach();
            return S_OK;
        }

        /* A second batch of returned bytes is dropped while the first is still unread */
        STDMETHODIMP
        Unread(
            wss::IBuffer *Bytes) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_Inner)
                return RO_E_CLOSED;
            if (m_Saved.Data || !Bytes)
                return S_OK;
            return m_Saved.Adopt(Bytes);
        }

        STDMETHODIMP
        TakeUnread(
            wss::IBuffer **Bytes) override
        {
            if (!Bytes)
                return E_POINTER;
            *Bytes = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_Inner)
                return RO_E_CLOSED;
            WtByteStore Saved = std::move(m_Saved);
            m_Saved.Clear();
            if (!Saved.Data)
                return S_OK;
            Saved.Compact();
            Saved.Buffer->put_Length(Saved.Length);
            *Bytes = Saved.Buffer.Detach();
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wss::IInputStream> Inner;
            {
                std::scoped_lock Lock(m_Lock);
                Inner = std::move(m_Inner);
            }
            if (auto Closable = Inner.TryAs<wf::IClosable>())
                Closable->Close();
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<wss::IInputStream> m_Inner;
        WtByteStore m_Saved;
    };

    class DataReader final : public rt::Object<DataReader, wss::IDataReader, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.DataReader"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(wss::IDataReader), __uuidof(IWeakReferenceSource), __uuidof(IInspectable), __uuidof(wf::IClosable) };
            return List;
        }

        /* The stream goes into the global interface table, so any apartment may load from it */
        HRESULT
        AttachStream(
            wss::IInputStream *Stream) noexcept
        {
            return m_Stream.Register(Stream);
        }

        ~DataReader()
        {
            Close();
        }

        /* Reads the caller's memory in place, up to the buffer's length at this point */
        HRESULT
        Attach(
            wss::IBuffer *Buffer)
        {
            std::scoped_lock Lock(m_Lock);
            return m_Store.Adopt(Buffer);
        }

        STDMETHODIMP
        get_UnconsumedBufferLength(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            *Value = m_Store.Live();
            return S_OK;
        }

        /* The settings take any value; only the string calls look at the encoding */
        STDMETHODIMP
        get_UnicodeEncoding(
            wss::UnicodeEncoding *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Encoding.load();
            return S_OK;
        }

        STDMETHODIMP
        put_UnicodeEncoding(
            wss::UnicodeEncoding Value) override
        {
            m_Encoding.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_ByteOrder(
            wss::ByteOrder *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Order.load();
            return S_OK;
        }

        STDMETHODIMP
        put_ByteOrder(
            wss::ByteOrder Value) override
        {
            m_Order.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_InputStreamOptions(
            wss::InputStreamOptions *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Options.load();
            return S_OK;
        }

        STDMETHODIMP
        put_InputStreamOptions(
            wss::InputStreamOptions Value) override
        {
            m_Options.store(Value);
            return S_OK;
        }

        STDMETHODIMP ReadByte(BYTE *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadGuid(GUID *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadInt16(INT16 *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadInt32(INT32 *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadInt64(INT64 *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadUInt16(UINT16 *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadUInt32(UINT32 *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadUInt64(UINT64 *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadSingle(FLOAT *Value) override { return ReadValue(Value); }
        STDMETHODIMP ReadDouble(DOUBLE *Value) override { return ReadValue(Value); }

        STDMETHODIMP
        ReadBoolean(
            boolean *Value) override
        {
            BYTE Byte = 0;
            if (!Value)
                return E_POINTER;
            const HRESULT Status = ReadValue(&Byte);
            *Value = Byte != 0;
            return Status;
        }

        STDMETHODIMP
        ReadDateTime(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            return ReadValue(&Value->UniversalTime);
        }

        STDMETHODIMP
        ReadTimeSpan(
            wf::TimeSpan *Value) override
        {
            if (!Value)
                return E_POINTER;
            return ReadValue(&Value->Duration);
        }

        STDMETHODIMP
        ReadBytes(
            UINT32 Size,
            BYTE *Value) override
        {
            if (!Size)
                return TakeBytes(nullptr, 0);
            if (!Value)
                return E_POINTER;
            Value[0] = 0;
            return TakeBytes(Value, Size);
        }

        /* A new buffer holding a copy of the next Length bytes */
        STDMETHODIMP
        ReadBuffer(
            UINT32 Length,
            wss::IBuffer **Buffer) override
        {
            if (!Buffer)
                return E_POINTER;
            *Buffer = nullptr;

            rt::ComPtr<wss::IBuffer> Copy;
            rt::ComPtr<IBufferByteAccess> Access;
            BYTE *Data = nullptr;
            HRESULT Status = WtCreateBuffer(Length, false, Copy.Put());
            if (SUCCEEDED(Status))
                Status = Copy.As(Access);
            if (SUCCEEDED(Status))
                Status = Access->Buffer(&Data);
            if (SUCCEEDED(Status))
                Status = TakeBytes(Data, Length);
            if (FAILED(Status))
                return Status;
            Copy->put_Length(Length);
            *Buffer = Copy.Detach();
            return S_OK;
        }

        STDMETHODIMP
        ReadString(
            UINT32 CodeUnitCount,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            if (!CodeUnitCount)
                return S_OK;

            const wss::UnicodeEncoding Encoding = m_Encoding.load();
            const BYTE *Source = m_Store.Data + m_Store.Position;
            HSTRING_BUFFER Pending = nullptr;
            WCHAR *Text = nullptr;
            UINT32 Consumed;
            HRESULT Status;

            if (Encoding == wss::UnicodeEncoding_Utf16LE || Encoding == wss::UnicodeEncoding_Utf16BE)
            {
                if (m_Store.Live() / sizeof(WCHAR) < CodeUnitCount)
                    return E_BOUNDS;
                Status = WindowsPreallocateStringBuffer(CodeUnitCount, &Text, &Pending);
                if (FAILED(Status))
                    return Status;
                memcpy(Text, Source, CodeUnitCount * sizeof(WCHAR));
                if (Encoding == wss::UnicodeEncoding_Utf16BE)
                {
                    for (UINT32 Index = 0; Index < CodeUnitCount; Index++)
                        Text[Index] = WtOrdered(Text[Index], wss::ByteOrder_BigEndian);
                }
                Consumed = CodeUnitCount * sizeof(WCHAR);
            }
            else if (Encoding == wss::UnicodeEncoding_Utf8)
            {
                if (m_Store.Live() < CodeUnitCount)
                    return E_BOUNDS;
                const int Units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<const char *>(Source), static_cast<int>(CodeUnitCount), nullptr, 0);
                if (Units == 0)
                    return HRESULT_FROM_WIN32(GetLastError());
                Status = WindowsPreallocateStringBuffer(static_cast<UINT32>(Units), &Text, &Pending);
                if (FAILED(Status))
                    return Status;
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<const char *>(Source), static_cast<int>(CodeUnitCount), Text, Units) == 0)
                {
                    Status = HRESULT_FROM_WIN32(GetLastError());
                    WindowsDeleteStringBuffer(Pending);
                    return Status;
                }
                Consumed = CodeUnitCount;
            }
            else
            {
                return E_UNEXPECTED;
            }

            Status = WindowsPromoteStringBuffer(Pending, Value);
            if (FAILED(Status))
            {
                WindowsDeleteStringBuffer(Pending);
                return Status;
            }
            m_Store.Position += Consumed;
            return S_OK;
        }

        STDMETHODIMP
        LoadAsync(
            UINT32 Count,
            wf::IAsyncOperation<UINT32> **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;

            rt::ComPtr<LoadOperation> Load = rt::Make<LoadOperation>();
            if (!Load)
                return E_OUTOFMEMORY;
            const HRESULT Status = StartLoad(Load.Get(), Count);
            if (FAILED(Status))
                return Status;
            *Operation = Load.Detach();
            return S_OK;
        }

        /* Hands over the unread bytes in this reader's buffer, moved to its start; the reader is left empty */
        STDMETHODIMP
        DetachBuffer(
            wss::IBuffer **Buffer) override
        {
            if (!Buffer)
                return E_POINTER;
            *Buffer = nullptr;

            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            WtByteStore Taken = std::move(m_Store);
            m_Store.Clear();

            HRESULT Status = S_OK;
            if (m_Loading && Taken.Data)
            {
                /* A load in progress still writes into that memory, so the caller gets a copy */
                WtByteStore Copy;
                Status = Copy.Reserve(Taken.Live());
                if (FAILED(Status))
                    return Status;
                Copy.Append(Taken.Data + Taken.Position, Taken.Live());
                Taken = std::move(Copy);
            }
            if (!Taken.Data)
                Status = Taken.Reserve(0);
            if (FAILED(Status))
                return Status;
            Taken.Compact();
            Taken.Buffer->put_Length(Taken.Length);
            *Buffer = Taken.Buffer.Detach();
            return S_OK;
        }

        /*
         * Gives the stream back. Unread bytes go back to it: a random access stream is rewound over them,
         * any other stream is wrapped so they are read again first.
         */
        STDMETHODIMP
        DetachStream(
            wss::IInputStream **Stream) override
        {
            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;

            WtByteStore Unread;
            rt::ComPtr<wss::IInputStream> Source;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return RO_E_CLOSED;
                if (m_Loading)
                    return HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION);
                Unread = m_Store;
                Source = m_Stream.Get();
            }
            if (!Source)
                return S_OK;

            rt::ComPtr<wss::IInputStream> Result;
            HRESULT Status = Unread.Live() ? GiveBack(Source.Get(), Unread, Result) : S_OK;
            if (!Unread.Live())
                Result = Source;
            if (FAILED(Status))
                return Status;

            std::scoped_lock Lock(m_Lock);
            if (!m_Closed)
            {
                m_Store.Clear();
                m_Stream.Reset();
            }
            *Stream = Result.Detach();
            return S_OK;
        }

        /* Closes the stream too, unless it was detached */
        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Stream;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return S_OK;
                if (m_Stream)
                    Stream = m_Stream.Get().TryAs<wf::IClosable>();
                m_Stream.Reset();
                m_Store.Clear();
                m_Closed = true;
            }
            if (Stream)
                Stream->Close();
            return S_OK;
        }

    private:
        HRESULT
        TakeBytes(
            void *Target,
            UINT32 Size)
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            if (m_Store.Live() < Size)
                return E_BOUNDS;
            if (Size)
                memcpy(Target, m_Store.Data + m_Store.Position, Size);
            m_Store.Position += Size;
            return S_OK;
        }

        template <class T>
        HRESULT
        ReadValue(
            T *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = T();
            T Raw;
            const HRESULT Status = TakeBytes(&Raw, sizeof(Raw));
            if (SUCCEEDED(Status))
                *Value = WtOrdered(Raw, m_Order.load());
            return Status;
        }

        HRESULT
        GiveBack(
            wss::IInputStream *Source,
            WtByteStore &Unread,
            rt::ComPtr<wss::IInputStream> &Result)
        {
            rt::ComPtr<wss::IRandomAccessStream> Seekable;
            HRESULT Status = Source->QueryInterface(__uuidof(wss::IRandomAccessStream), Seekable.PutVoid());
            if (SUCCEEDED(Status))
            {
                UINT64 Position = 0;
                Status = Seekable->get_Position(&Position);
                if (SUCCEEDED(Status) && Position < Unread.Live())
                    Status = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
                if (SUCCEEDED(Status))
                    Status = Seekable->Seek(Position - Unread.Live());
                if (SUCCEEDED(Status))
                    Result = Source;
                return Status;
            }
            if (Status != E_NOINTERFACE)
                return Status;

            Unread.Compact();
            Unread.Buffer->put_Length(Unread.Length);

            rt::ComPtr<IUnreadInputStream> Existing;
            if (SUCCEEDED(Source->QueryInterface(__uuidof(IUnreadInputStream), Existing.PutVoid())))
            {
                Status = Existing->Unread(Unread.Buffer.Get());
                if (SUCCEEDED(Status))
                    Result = Source;
                return Status;
            }

            rt::ComPtr<UnreadInputStream> Wrapper = rt::Make<UnreadInputStream>(Source);
            if (!Wrapper)
                return E_OUTOFMEMORY;
            Status = Wrapper->Unread(Unread.Buffer.Get());
            if (SUCCEEDED(Status))
                Result = Wrapper.Get();
            return Status;
        }

        /*
         * Reads at most Count more bytes after the unread ones, with one call to the stream. The bytes go
         * straight into the reader's memory; reads made meanwhile are kept.
         */
        HRESULT
        StartLoad(
            LoadOperation *Load,
            UINT32 Count)
        {
            WtByteStore Target;
            UINT32 Start;
            rt::ComPtr<wss::IInputStream> Stream;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return RO_E_CLOSED;
                if (m_Loading)
                    return HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION);
                Stream = m_Stream.Get();
                if (!Stream)
                    return HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION);
                Target = m_Store;
                Start = m_Store.Position;
                m_Loading = true;
            }

            HRESULT Status = Target.Reserve(Count);
            rt::ComPtr<wss::IBuffer> Window;
            if (SUCCEEDED(Status))
            {
                if (Target.Length)
                    Status = WtCreateBufferOver(Target.Data + Target.Length, Count, Target.Buffer.Get(), Window.Put());
                else
                    Window = Target.Buffer;
            }
            rt::ComPtr<WtReadOperation> Inner;
            if (SUCCEEDED(Status))
                Status = Stream->ReadAsync(Window.Get(), Count, m_Options.load(), Inner.Put());
            if (SUCCEEDED(Status) && !Inner)
                Status = E_UNEXPECTED;
            if (FAILED(Status))
            {
                std::scoped_lock Lock(m_Lock);
                m_Loading = false;
                return Status;
            }

            Load->SetInner(Inner.Get());
            rt::ComPtr<DataReader> Self(this);
            rt::ComPtr<LoadOperation> Outer(Load);
            auto Done = rt::MakeDelegate<ReadHandler>(
                [Self, Outer, Target, Start](WtReadOperation *Finished, wf::AsyncStatus Outcome) mutable -> HRESULT {
                    UINT32 Delivered = 0;
                    const HRESULT Status = Self->FinishLoad(Finished, Outcome, Target, Start, &Delivered);
                    if (Outcome == wf::AsyncStatus_Canceled)
                        Outer->ReportCanceled();
                    else if (FAILED(Status))
                        Outer->Fail(Status);
                    else
                        Outer->Complete(Delivered);
                    return S_OK;
                });
            if (!Done)
            {
                std::scoped_lock Lock(m_Lock);
                m_Loading = false;
                return E_OUTOFMEMORY;
            }
            Inner->put_Completed(Done.Get());
            return S_OK;
        }

        /* Adds what the stream delivered to Target and makes it the reader's store again */
        HRESULT
        FinishLoad(
            WtReadOperation *Finished,
            wf::AsyncStatus Outcome,
            WtByteStore &Target,
            UINT32 Start,
            UINT32 *Delivered)
        {
            HRESULT Status = S_OK;
            if (Outcome != wf::AsyncStatus_Canceled)
            {
                rt::ComPtr<wss::IBuffer> Result;
                Status = Finished->GetResults(Result.Put());
                if (SUCCEEDED(Status) && !Result)
                    Status = E_POINTER;
                BYTE *Data = nullptr;
                UINT32 Length = 0;
                if (SUCCEEDED(Status))
                    Status = ReadResult(Result.Get(), &Data, &Length);
                if (SUCCEEDED(Status) && Data != Target.Data + Target.Length)
                {
                    if (Length > Target.Free())
                        Status = E_INVALIDARG;
                    else
                        memcpy(Target.Data + Target.Length, Data, Length);
                }
                if (SUCCEEDED(Status))
                {
                    Target.Length += Length;
                    *Delivered = Length;
                }
            }

            std::scoped_lock Lock(m_Lock);
            if (SUCCEEDED(Status) && Outcome != wf::AsyncStatus_Canceled)
            {
                /* Reads made during the load moved the reader's position; a detached buffer drops the old bytes */
                if (m_Store.Data)
                    Target.Position += m_Store.Position - Start;
                else
                    Target.Position = Target.Length - *Delivered;
                if (!m_Closed)
                    m_Store = Target;
            }
            m_Loading = false;
            return Status;
        }

        std::mutex m_Lock;
        WtByteStore m_Store;
        rt::GlobalPtr<wss::IInputStream> m_Stream;
        bool m_Loading = false;
        std::atomic<bool> m_Closed{ false };
        std::atomic<wss::InputStreamOptions> m_Options{ wss::InputStreamOptions_None };
        std::atomic<wss::UnicodeEncoding> m_Encoding{ wss::UnicodeEncoding_Utf8 };
        std::atomic<wss::ByteOrder> m_Order{ wss::ByteOrder_BigEndian };
    };

    class DataReaderFactory final : public rt::ActivationFactory<DataReaderFactory, wss::IDataReaderFactory, wss::IDataReaderStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.DataReader"; }

        STDMETHODIMP
        CreateDataReader(
            wss::IInputStream *InputStream,
            wss::IDataReader **Reader) override
        {
            if (!Reader)
                return E_POINTER;
            *Reader = nullptr;
            rt::ComPtr<DataReader> Created = rt::Make<DataReader>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->AttachStream(InputStream);
            if (FAILED(Status))
                return Status;
            *Reader = Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        FromBuffer(
            wss::IBuffer *Buffer,
            wss::IDataReader **Reader) override
        {
            if (!Reader)
                return E_POINTER;
            *Reader = nullptr;
            if (!Buffer)
                return E_INVALIDARG;
            return WtCreateDataReader(Buffer, Reader);
        }
    };
}

HRESULT
WtCreateDataReader(
    _In_ wss::IBuffer *Buffer,
    _Outptr_ wss::IDataReader **Reader) noexcept
{
    *Reader = nullptr;
    rt::ComPtr<DataReader> Created = rt::Make<DataReader>();
    if (!Created)
        return E_OUTOFMEMORY;
    const HRESULT Status = Created->Attach(Buffer);
    if (FAILED(Status))
        return Status;
    *Reader = Created.Detach();
    return S_OK;
}

HRESULT
WtCreateDataReaderFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DataReaderFactory>(Factory);
}
