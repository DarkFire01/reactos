/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Blocking stream reads and writes and the helpers they share
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.storage.hpp"

namespace
{
    /* A fixed size buffer over memory someone else owns */
    class BorrowedBuffer final : public rt::Object<BorrowedBuffer, wss::IBuffer, rt::Cloaked<IBufferByteAccess>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IBuffer"; }

        BorrowedBuffer(
            BYTE *Data,
            UINT32 Capacity,
            UINT32 Length) noexcept : m_Data(Data), m_Capacity(Capacity), m_Length(Length)
        {
        }

        STDMETHODIMP
        get_Capacity(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Capacity;
            return S_OK;
        }

        STDMETHODIMP
        get_Length(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Length;
            return S_OK;
        }

        STDMETHODIMP
        put_Length(
            UINT32 Value) override
        {
            if (Value > m_Capacity)
                return E_INVALIDARG;
            m_Length = Value;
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

    private:
        BYTE *m_Data;
        UINT32 m_Capacity;
        std::atomic<UINT32> m_Length;
    };

    bool
    SameObject(
        IUnknown *Left,
        IUnknown *Right) noexcept
    {
        rt::ComPtr<IUnknown> First;
        rt::ComPtr<IUnknown> Second;

        if (!Left || !Right)
            return Left == Right;
        Left->QueryInterface(IID_IUnknown, First.PutVoid());
        Right->QueryInterface(IID_IUnknown, Second.PutVoid());
        return First.Get() == Second.Get();
    }
}

HRESULT
WsCreateBufferOver(
    _In_ BYTE *Data,
    _In_ UINT32 Capacity,
    _In_ UINT32 Length,
    _Outptr_ wss::IBuffer **Buffer) noexcept
{
    return rt::MakeAs<wss::IBuffer>(new (std::nothrow) BorrowedBuffer(Data, Capacity, Length), Buffer);
}

HRESULT
WsSyncRead(
    _In_ wss::IInputStream *Stream,
    _Out_writes_bytes_to_(Count, *Read) BYTE *Data,
    _In_ UINT32 Count,
    _Out_ UINT32 *Read) noexcept
{
    rt::ComPtr<wss::IBuffer> Target;
    rt::ComPtr<WsReadOperation> Pending;
    rt::ComPtr<wss::IBuffer> Result;

    *Read = 0;
    HRESULT Status = WsCreateBufferOver(Data, Count, 0, Target.Put());
    if (SUCCEEDED(Status))
        Status = Stream->ReadAsync(Target.Get(), Count, wss::InputStreamOptions_ReadAhead, Pending.Put());
    if (SUCCEEDED(Status) && !Pending)
        Status = E_UNEXPECTED;
    if (SUCCEEDED(Status))
        Status = WsWait(Pending.Get());
    if (SUCCEEDED(Status))
        Status = Pending->GetResults(Result.Put());
    if (SUCCEEDED(Status) && !Result)
        Status = E_UNEXPECTED;
    if (SUCCEEDED(Status))
        Status = Result->get_Length(Read);
    if (FAILED(Status))
        return Status;

    /* A stream may answer with a buffer of its own; its bytes are copied into the caller's memory */
    if (*Read > Count)
        *Read = Count;
    if (!SameObject(Result.Get(), Target.Get()) && *Read)
    {
        rt::ComPtr<IBufferByteAccess> Access;
        BYTE *Source = nullptr;
        Status = Result->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
        if (SUCCEEDED(Status))
            Status = Access->Buffer(&Source);
        if (FAILED(Status))
            return Status;
        memcpy(Data, Source, *Read);
    }
    return *Read != Count ? S_FALSE : S_OK;
}

HRESULT
WsSyncWrite(
    _In_ wss::IOutputStream *Stream,
    _In_reads_bytes_(Count) const BYTE *Data,
    _In_ UINT32 Count,
    _Out_ UINT32 *Written) noexcept
{
    rt::ComPtr<wss::IBuffer> Source;
    rt::ComPtr<WsWriteOperation> Pending;

    *Written = 0;
    HRESULT Status = WsCreateBufferOver(const_cast<BYTE *>(Data), Count, Count, Source.Put());
    if (SUCCEEDED(Status))
        Status = Stream->WriteAsync(Source.Get(), Pending.Put());
    if (SUCCEEDED(Status) && !Pending)
        Status = E_UNEXPECTED;
    if (SUCCEEDED(Status))
        Status = WsWait(Pending.Get());
    if (SUCCEEDED(Status))
        Status = Pending->GetResults(Written);
    return Status;
}

VOID
WsCloseObject(
    _In_opt_ IUnknown *Object) noexcept
{
    rt::ComPtr<wf::IClosable> Closable;

    if (Object && SUCCEEDED(Object->QueryInterface(__uuidof(wf::IClosable), Closable.PutVoid())))
        Closable->Close();
}

HRESULT
WsReportError(
    _In_ HRESULT Error,
    _In_z_ PCWSTR Message) noexcept
{
    RoOriginateErrorW(Error, static_cast<UINT>(wcslen(Message)), Message);
    return Error;
}
