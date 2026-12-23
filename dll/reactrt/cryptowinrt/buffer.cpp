/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Buffers handed out by the cryptography classes and shared helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    typedef HRESULT (WINAPI *PFN_GET_BUFFER_MARSHALER)(IMarshal **Marshaler);

    /* wintypes.dll has no import library, so the buffer marshaler is looked up on first use */
    HRESULT
    LoadBufferMarshaler(
        _Outptr_ IMarshal **Marshaler)
    {
        static std::atomic<PFN_GET_BUFFER_MARSHALER> Routine{ nullptr };
        PFN_GET_BUFFER_MARSHALER Found = Routine.load();

        *Marshaler = nullptr;
        if (!Found)
        {
            HMODULE Module = LoadLibraryW(L"wintypes.dll");
            if (!Module)
                return HRESULT_FROM_WIN32(GetLastError());

            Found = reinterpret_cast<PFN_GET_BUFFER_MARSHALER>(GetProcAddress(Module, "RoGetBufferMarshaler"));
            if (!Found)
            {
                const DWORD Error = GetLastError();
                FreeLibrary(Module);
                return HRESULT_FROM_WIN32(Error);
            }

            /* The module stays loaded for as long as the routine is cached */
            PFN_GET_BUFFER_MARSHALER Expected = nullptr;
            if (!Routine.compare_exchange_strong(Expected, Found))
                FreeLibrary(Module);
        }
        return Found(Marshaler);
    }

    /* Fixed capacity buffer over CoTaskMemAlloc memory; marshals by value through the runtime's marshaler */
    class CryptoBuffer final
        : public rt::Object<CryptoBuffer, wss::IBuffer, rt::Cloaked<IBufferByteAccess>, rt::Cloaked<IMarshal>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.IBuffer"; }

        CryptoBuffer(
            BYTE *Data,
            UINT32 Capacity,
            UINT32 Length) noexcept : m_Data(Data), m_Capacity(Capacity), m_Length(Length)
        {
        }

        ~CryptoBuffer()
        {
            CoTaskMemFree(m_Data);
            if (IMarshal *Marshaler = m_Marshaler.load())
                Marshaler->Release();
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
            *Value = m_Length.load();
            return S_OK;
        }

        STDMETHODIMP
        put_Length(
            UINT32 Value) override
        {
            if (Value > m_Capacity)
            {
                RoOriginateErrorW(E_INVALIDARG, 8, L"cbLength");
                return E_INVALIDARG;
            }
            m_Length.store(Value);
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
            IMarshal *Marshaler;
            const HRESULT Status = Marshal(&Marshaler);
            if (FAILED(Status))
                return Status;
            return Marshaler->GetUnmarshalClass(Iid, Object, Context, ContextData, Flags, Clsid);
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
            IMarshal *Marshaler;
            const HRESULT Status = Marshal(&Marshaler);
            if (FAILED(Status))
                return Status;
            return Marshaler->GetMarshalSizeMax(Iid, Object, Context, ContextData, Flags, Size);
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
            IMarshal *Marshaler;
            const HRESULT Status = Marshal(&Marshaler);
            if (FAILED(Status))
                return Status;
            return Marshaler->MarshalInterface(Stream, Iid, Object, Context, ContextData, Flags);
        }

        STDMETHODIMP
        UnmarshalInterface(
            IStream *Stream,
            REFIID Iid,
            void **Object) override
        {
            IMarshal *Marshaler;
            const HRESULT Status = Marshal(&Marshaler);
            if (FAILED(Status))
                return Status;
            return Marshaler->UnmarshalInterface(Stream, Iid, Object);
        }

        STDMETHODIMP
        ReleaseMarshalData(
            IStream *Stream) override
        {
            IMarshal *Marshaler;
            const HRESULT Status = Marshal(&Marshaler);
            if (FAILED(Status))
                return Status;
            return Marshaler->ReleaseMarshalData(Stream);
        }

        STDMETHODIMP
        DisconnectObject(
            DWORD Reserved) override
        {
            IMarshal *Marshaler;
            const HRESULT Status = Marshal(&Marshaler);
            if (FAILED(Status))
                return Status;
            return Marshaler->DisconnectObject(Reserved);
        }

    private:
        /* The shared marshaler, fetched once; the pointer handed back is borrowed */
        HRESULT
        Marshal(
            _Outptr_ IMarshal **Marshaler) noexcept
        {
            IMarshal *Current = m_Marshaler.load();

            if (!Current)
            {
                IMarshal *Created;
                const HRESULT Status = LoadBufferMarshaler(&Created);
                if (FAILED(Status))
                    return Status;
                if (m_Marshaler.compare_exchange_strong(Current, Created))
                    Current = Created;
                else
                    Created->Release();
            }
            *Marshaler = Current;
            return S_OK;
        }

        BYTE *m_Data;
        const UINT32 m_Capacity;
        std::atomic<UINT32> m_Length;
        std::atomic<IMarshal *> m_Marshaler{ nullptr };
    };
}

HRESULT
CwFromStatus(
    _In_ NTSTATUS Status)
{
    if (Status >= 0)
        return S_OK;

    /* Statuses without a Win32 error keep their own value, tagged as NTSTATUS */
    const ULONG Error = RtlNtStatusToDosError(Status);
    if (Error == 0 || Error == ERROR_MR_MID_NOT_FOUND)
        return static_cast<HRESULT>(Status | 0x10000000);
    return HRESULT_FROM_WIN32(Error);
}

HRESULT
CwReadBuffer(
    _In_opt_ wss::IBuffer *Buffer,
    _Outptr_result_maybenull_ BYTE **Data,
    _Out_ UINT32 *Size)
{
    rt::ComPtr<IBufferByteAccess> Access;
    UINT32 Length = 0;
    BYTE *Bytes = nullptr;

    *Data = nullptr;
    *Size = 0;
    if (!Buffer)
        return S_OK;

    HRESULT Status = Buffer->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
    if (SUCCEEDED(Status))
        Status = Buffer->get_Length(&Length);
    if (SUCCEEDED(Status))
        Status = Access->Buffer(&Bytes);
    if (FAILED(Status))
        return Status;

    *Data = Bytes;
    *Size = Length;
    return S_OK;
}

HRESULT
CwWrapMemory(
    _In_opt_ BYTE *Data,
    _In_ UINT32 Capacity,
    _In_ UINT32 Length,
    _Outptr_ wss::IBuffer **Buffer)
{
    *Buffer = nullptr;

    CryptoBuffer *Created = new (std::nothrow) CryptoBuffer(Data, Capacity, Length);
    if (!Created)
    {
        CoTaskMemFree(Data);
        return E_OUTOFMEMORY;
    }
    *Buffer = static_cast<wss::IBuffer *>(Created);
    return S_OK;
}

HRESULT
CwCopyToBuffer(
    _In_reads_bytes_opt_(Size) const BYTE *Data,
    _In_ UINT32 Size,
    _Outptr_ wss::IBuffer **Buffer)
{
    *Buffer = nullptr;

    BYTE *Copy = static_cast<BYTE *>(CoTaskMemAlloc(Size));
    if (!Copy)
        return E_OUTOFMEMORY;
    if (Size)
        CopyMemory(Copy, Data, Size);
    return CwWrapMemory(Copy, Size, Size, Buffer);
}
