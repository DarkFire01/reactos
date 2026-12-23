/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Streams.DataWriter
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bytestore.hpp"

namespace wss = ABI::Windows::Storage::Streams;
namespace wf = ABI::Windows::Foundation;
using Windows::Storage::Streams::IBufferByteAccess;

namespace
{
    using StoreOperation = rt::AsyncOperation<wf::IAsyncOperation<UINT32>>;
    using FlushOperation = rt::AsyncOperation<wf::IAsyncOperation<bool>>;

    /* Code units of a string in an encoding: UTF-16 units, or UTF-8 bytes */
    HRESULT
    MeasureText(
        HSTRING Text,
        wss::UnicodeEncoding Encoding,
        UINT32 *Units) noexcept
    {
        *Units = 0;
        const std::wstring_view Source = rt::View(Text);

        if (Encoding == wss::UnicodeEncoding_Utf16LE || Encoding == wss::UnicodeEncoding_Utf16BE)
        {
            *Units = static_cast<UINT32>(Source.size());
            return S_OK;
        }
        if (Encoding != wss::UnicodeEncoding_Utf8)
            return E_UNEXPECTED;
        if (Source.empty())
            return S_OK;

        const int Bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Source.data(), static_cast<int>(Source.size()), nullptr, 0, nullptr, nullptr);
        if (Bytes == 0)
        {
            const DWORD Error = GetLastError();
            if (Error != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Error);
        }
        *Units = static_cast<UINT32>(Bytes);
        return S_OK;
    }

    class DataWriter final : public rt::Object<DataWriter, wss::IDataWriter, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.DataWriter"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(wss::IDataWriter), __uuidof(IWeakReferenceSource), __uuidof(IInspectable), __uuidof(wf::IClosable) };
            return List;
        }

        /* The stream goes into the global interface table, so any apartment may store to it */
        HRESULT
        Attach(
            wss::IOutputStream *Stream) noexcept
        {
            return m_Stream.Register(Stream);
        }

        ~DataWriter()
        {
            Close();
        }

        STDMETHODIMP
        get_UnstoredBufferLength(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            *Value = m_Store.Length;
            return S_OK;
        }

        /* Encoding and byte order take any value; a bad encoding only fails the string calls */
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

        STDMETHODIMP WriteByte(BYTE Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteBoolean(boolean Value) override { return WriteValue<BYTE>(Value ? 1 : 0); }
        STDMETHODIMP WriteGuid(GUID Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteInt16(INT16 Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteInt32(INT32 Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteInt64(INT64 Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteUInt16(UINT16 Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteUInt32(UINT32 Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteUInt64(UINT64 Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteSingle(FLOAT Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteDouble(DOUBLE Value) override { return WriteValue(Value); }
        STDMETHODIMP WriteDateTime(wf::DateTime Value) override { return WriteValue(Value.UniversalTime); }
        STDMETHODIMP WriteTimeSpan(wf::TimeSpan Value) override { return WriteValue(Value.Duration); }

        STDMETHODIMP
        WriteBytes(
            UINT32 Size,
            BYTE *Value) override
        {
            if (Size && !Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return AppendLocked(Value, Size);
        }

        /* Writes the buffer's Length bytes */
        STDMETHODIMP
        WriteBuffer(
            wss::IBuffer *Buffer) override
        {
            BYTE *Data = nullptr;
            UINT32 Length = 0;
            if (Buffer)
            {
                rt::ComPtr<IBufferByteAccess> Access;
                HRESULT Status = Buffer->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Access->Buffer(&Data);
                if (SUCCEEDED(Status))
                    Status = Buffer->get_Length(&Length);
                if (FAILED(Status))
                    return Status;
            }
            return WriteBytes(Length, Data);
        }

        /* The range is checked against the buffer's capacity, not its length */
        STDMETHODIMP
        WriteBufferRange(
            wss::IBuffer *Buffer,
            UINT32 Start,
            UINT32 Count) override
        {
            BYTE *Data = nullptr;
            UINT32 Capacity = 0;
            if (Buffer)
            {
                rt::ComPtr<IBufferByteAccess> Access;
                HRESULT Status = Buffer->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Access->Buffer(&Data);
                if (SUCCEEDED(Status))
                    Status = Buffer->get_Capacity(&Capacity);
                if (FAILED(Status))
                    return Status;
            }
            if (Start > Capacity || Count > Capacity - Start)
                return Buffer ? E_BOUNDS : E_POINTER;
            return WriteBytes(Count, Data ? Data + Start : nullptr);
        }

        STDMETHODIMP
        WriteString(
            HSTRING Value,
            UINT32 *CodeUnitCount) override
        {
            if (!CodeUnitCount)
                return E_POINTER;
            const wss::UnicodeEncoding Encoding = m_Encoding.load();
            UINT32 Units = 0;
            HRESULT Status = MeasureText(Value, Encoding, &Units);
            if (FAILED(Status))
            {
                *CodeUnitCount = 0;
                return Status;
            }
            *CodeUnitCount = 0;

            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            if (!Units)
                return S_OK;

            const std::wstring_view Source = rt::View(Value);
            if (Encoding == wss::UnicodeEncoding_Utf8)
            {
                Status = m_Store.Reserve(Units);
                if (FAILED(Status))
                    return Status;
                const int Written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Source.data(), static_cast<int>(Source.size()),
                                                        reinterpret_cast<char *>(m_Store.Data + m_Store.Length), static_cast<int>(Units), nullptr, nullptr);
                if (Written == 0)
                    return HRESULT_FROM_WIN32(GetLastError());
                m_Store.Length += Units;
            }
            else
            {
                Status = m_Store.Reserve(Units * sizeof(WCHAR));
                if (FAILED(Status))
                    return Status;
                for (const WCHAR Unit : Source)
                {
                    const WCHAR Stored = Encoding == wss::UnicodeEncoding_Utf16BE ? WtOrdered(Unit, wss::ByteOrder_BigEndian) : Unit;
                    m_Store.Append(&Stored, sizeof(Stored));
                }
            }
            *CodeUnitCount = Units;
            return S_OK;
        }

        /* Works on a closed writer too */
        STDMETHODIMP
        MeasureString(
            HSTRING Value,
            UINT32 *CodeUnitCount) override
        {
            if (!CodeUnitCount)
                return E_POINTER;
            return MeasureText(Value, m_Encoding.load(), CodeUnitCount);
        }

        STDMETHODIMP
        StoreAsync(
            wf::IAsyncOperation<UINT32> **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Closed)
                return RO_E_CLOSED;

            rt::ComPtr<StoreOperation> Store = rt::Make<StoreOperation>();
            if (!Store)
                return E_OUTOFMEMORY;
            const HRESULT Status = StartStore(Store.Get());
            if (FAILED(Status))
                return Status;
            *Operation = Store.Detach();
            return S_OK;
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            if (!Operation)
                return E_POINTER;

            rt::ComPtr<wss::IOutputStream> Stream;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return RO_E_CLOSED;
                Stream = m_Stream.Get();
            }
            if (!Stream)
                return HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION);

            rt::ComPtr<FlushOperation> Flush = rt::Make<FlushOperation>();
            if (!Flush)
                return E_OUTOFMEMORY;

            rt::ComPtr<IInspectable> Started;
            rt::ComPtr<wf::IAsyncOperation<bool>> Inner;
            HRESULT Status = Stream->FlushAsync(Started.Put());
            if (SUCCEEDED(Status) && !Started)
                Status = E_UNEXPECTED;
            if (SUCCEEDED(Status))
                Status = Started.As(Inner);
            if (FAILED(Status))
                return Status;

            Flush->SetInner(Inner.Get());
            auto Done = rt::MakeDelegate<wf::IAsyncOperationCompletedHandler<bool>>(
                [Flush](wf::IAsyncOperation<bool> *Finished, wf::AsyncStatus Outcome) -> HRESULT {
                    if (Outcome == wf::AsyncStatus_Canceled)
                    {
                        Flush->ReportCanceled();
                        return S_OK;
                    }
                    boolean Result = FALSE;
                    const HRESULT Status = Finished->GetResults(&Result);
                    if (FAILED(Status))
                        Flush->Fail(Status);
                    else
                        Flush->Complete(Result);
                    return S_OK;
                });
            if (!Done || FAILED(Inner->put_Completed(Done.Get())))
                Flush->Fail(Done ? E_FAIL : E_OUTOFMEMORY);
            *Operation = static_cast<wf::IAsyncOperation<bool> *>(Flush.Detach());
            return S_OK;
        }

        /* Hands over the writer's own buffer with what was written; the writer starts a new one */
        STDMETHODIMP
        DetachBuffer(
            wss::IBuffer **Buffer) override
        {
            if (!Buffer)
                return E_POINTER;
            *Buffer = nullptr;

            WtByteStore Taken;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return RO_E_CLOSED;
                Taken = m_Store;
            }
            HRESULT Status = S_OK;
            if (!Taken.Data)
                Status = Taken.Reserve(0);
            if (SUCCEEDED(Status))
                Status = Taken.Buffer->put_Length(Taken.Length);
            if (FAILED(Status))
                return Status;

            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            m_Store.Clear();
            *Buffer = Taken.Buffer.Detach();
            return S_OK;
        }

        STDMETHODIMP
        DetachStream(
            wss::IOutputStream **OutputStream) override
        {
            if (!OutputStream)
                return E_POINTER;
            *OutputStream = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return RO_E_CLOSED;
            if (m_Storing)
                return HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION);
            *OutputStream = m_Stream.Get().Detach();
            m_Stream.Reset();
            return S_OK;
        }

        /* Drops unstored bytes and closes the stream, unless it was detached */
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
        AppendLocked(
            const void *Source,
            UINT32 Size)
        {
            if (m_Closed)
                return RO_E_CLOSED;
            if (Size > m_Store.Free())
            {
                const HRESULT Status = m_Store.Reserve(Size);
                if (FAILED(Status))
                    return Status;
            }
            if (Size)
                m_Store.Append(Source, Size);
            return S_OK;
        }

        template <class T>
        HRESULT
        WriteValue(
            T Value)
        {
            const T Ordered = WtOrdered(Value, m_Order.load());
            std::scoped_lock Lock(m_Lock);
            return AppendLocked(&Ordered, sizeof(Ordered));
        }

        /*
         * Hands the unstored bytes to the stream in the writer's own buffer. The writer gets the buffer
         * back, emptied, when the write ends; a write that fails to start puts the bytes back in front.
         */
        HRESULT
        StartStore(
            StoreOperation *Store)
        {
            rt::ComPtr<wss::IOutputStream> Stream;
            WtByteStore Pending;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return RO_E_CLOSED;
                Stream = m_Stream.Get();
                if (!Stream)
                    return HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION);
                if (!m_Store.Length)
                {
                    Store->Complete(0);
                    return S_OK;
                }
                const HRESULT Status = m_Store.Buffer->put_Length(m_Store.Length);
                if (FAILED(Status))
                    return Status;
                m_Storing++;
                std::swap(Pending, m_Store);
            }

            rt::ComPtr<wf::IAsyncOperationWithProgress<UINT32, UINT32>> Inner;
            HRESULT Status = Stream->WriteAsync(Pending.Buffer.Get(), Inner.Put());
            if (SUCCEEDED(Status) && !Inner)
                Status = E_UNEXPECTED;
            if (FAILED(Status))
            {
                std::scoped_lock Lock(m_Lock);
                PutBack(Pending);
                m_Storing--;
                return Status;
            }

            Store->SetInner(Inner.Get());
            rt::ComPtr<DataWriter> Self(this);
            rt::ComPtr<StoreOperation> Outer(Store);
            auto Done = rt::MakeDelegate<wf::IAsyncOperationWithProgressCompletedHandler<UINT32, UINT32>>(
                [Self, Outer, Pending](wf::IAsyncOperationWithProgress<UINT32, UINT32> *Finished, wf::AsyncStatus Outcome) mutable -> HRESULT {
                    Self->FinishStore(Pending);
                    if (Outcome == wf::AsyncStatus_Canceled)
                    {
                        Outer->ReportCanceled();
                        return S_OK;
                    }
                    UINT32 Written = 0;
                    const HRESULT Status = Finished->GetResults(&Written);
                    if (FAILED(Status))
                        Outer->Fail(Status);
                    else
                        Outer->Complete(Written);
                    return S_OK;
                });
            if (!Done)
                return E_OUTOFMEMORY;
            Inner->put_Completed(Done.Get());
            return S_OK;
        }

        /* The stored bytes count as written whatever the outcome; an empty writer reuses the buffer */
        void
        FinishStore(
            WtByteStore &Pending)
        {
            std::scoped_lock Lock(m_Lock);
            m_Storing--;
            if (!m_Store.Data && !m_Closed)
            {
                Pending.Length = Pending.Position = 0;
                m_Store = Pending;
            }
            Pending.Clear();
        }

        /* Restores bytes a failed store took, ahead of anything written since */
        void
        PutBack(
            WtByteStore &Pending)
        {
            if (m_Closed)
                return;
            if (!m_Store.Data)
            {
                m_Store = Pending;
                return;
            }
            if (SUCCEEDED(Pending.Reserve(m_Store.Length)))
            {
                Pending.Append(m_Store.Data, m_Store.Length);
                m_Store = Pending;
            }
        }

        std::mutex m_Lock;
        WtByteStore m_Store;
        rt::GlobalPtr<wss::IOutputStream> m_Stream;
        UINT32 m_Storing = 0;
        std::atomic<bool> m_Closed{ false };
        std::atomic<wss::UnicodeEncoding> m_Encoding{ wss::UnicodeEncoding_Utf8 };
        std::atomic<wss::ByteOrder> m_Order{ wss::ByteOrder_BigEndian };
    };

    class DataWriterFactory final : public rt::ActivationFactory<DataWriterFactory, wss::IDataWriterFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.DataWriter"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(IActivationFactory), __uuidof(wss::IDataWriterFactory), __uuidof(IActivationFactory) };
            return List;
        }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) DataWriter(), Instance);
        }

        STDMETHODIMP
        CreateDataWriter(
            wss::IOutputStream *OutputStream,
            wss::IDataWriter **DataWriterOut) override
        {
            if (!DataWriterOut)
                return E_POINTER;
            *DataWriterOut = nullptr;
            rt::ComPtr<DataWriter> Created = rt::Make<DataWriter>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->Attach(OutputStream);
            if (FAILED(Status))
                return Status;
            *DataWriterOut = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
WtCreateDataWriter(
    _Outptr_ wss::IDataWriter **Writer) noexcept
{
    return rt::MakeAs<wss::IDataWriter>(new (std::nothrow) DataWriter(), Writer);
}

HRESULT
WtCreateDataWriterFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DataWriterFactory>(Factory);
}
