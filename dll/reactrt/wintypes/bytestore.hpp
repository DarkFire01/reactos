/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Growable byte store shared by DataReader and DataWriter
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "wintypes.hpp"

/*
 * Bytes [Position, Length) of a buffer's memory are the live data. The buffer is an internal IBuffer,
 * or the caller's own for a reader made over one; Length here is ours, not the buffer's.
 */
struct WtByteStore
{
    rt::ComPtr<ABI::Windows::Storage::Streams::IBuffer> Buffer;
    BYTE *Data = nullptr;
    UINT32 Length = 0;
    UINT32 Capacity = 0;
    UINT32 Position = 0;

    /* What a store without memory allocates first */
    static constexpr UINT32 FirstCapacity = 136;

    UINT32 Live() const noexcept { return Length - Position; }
    UINT32 Free() const noexcept { return Capacity - Length; }

    void
    Clear() noexcept
    {
        Buffer.Reset();
        Data = nullptr;
        Length = Capacity = Position = 0;
    }

    /* Takes a buffer's memory, capacity and length as they are now */
    HRESULT
    Adopt(
        ABI::Windows::Storage::Streams::IBuffer *Source) noexcept
    {
        rt::ComPtr<Windows::Storage::Streams::IBufferByteAccess> Access;
        UINT32 NewCapacity = 0, NewLength = 0;
        BYTE *NewData = nullptr;
        HRESULT Status = Source->QueryInterface(__uuidof(Windows::Storage::Streams::IBufferByteAccess), Access.PutVoid());
        if (SUCCEEDED(Status))
            Status = Source->get_Capacity(&NewCapacity);
        if (SUCCEEDED(Status))
            Status = Source->get_Length(&NewLength);
        if (SUCCEEDED(Status))
            Status = Access->Buffer(&NewData);
        if (FAILED(Status))
            return Status;
        Buffer = Source;
        Data = NewData;
        Capacity = NewCapacity;
        Length = NewLength;
        Position = 0;
        return S_OK;
    }

    /* Moves the live bytes to the front of the memory */
    void
    Compact() noexcept
    {
        if (!Position)
            return;
        memmove(Data, Data + Position, Live());
        Length -= Position;
        Position = 0;
    }

    /* Makes room for Wanted more bytes after Length; a new memory block grows by at least half */
    HRESULT
    Reserve(
        UINT32 Wanted) noexcept
    {
        if (!Data)
        {
            const HRESULT Status = Allocate(Wanted > FirstCapacity ? Wanted : FirstCapacity);
            if (FAILED(Status))
                return Status;
            Length = Position = 0;
            return S_OK;
        }
        if (Wanted <= Free())
            return S_OK;
        if (Wanted <= Position + Free())
        {
            Compact();
            return S_OK;
        }

        UINT32 Grown;
        if (FAILED(UIntAdd(Length, Wanted, &Grown)))
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        if (Grown - Capacity < Capacity / 2 && FAILED(UIntAdd(Capacity, Capacity / 2, &Grown)))
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);

        WtByteStore Larger;
        const HRESULT Status = Larger.Allocate(Grown);
        if (FAILED(Status))
            return Status;
        memcpy(Larger.Data, Data + Position, Live());
        Larger.Length = Live();
        *this = std::move(Larger);
        return S_OK;
    }

    void
    Append(
        const void *Source,
        UINT32 Size) noexcept
    {
        memcpy(Data + Length, Source, Size);
        Length += Size;
    }

private:
    HRESULT
    Allocate(
        UINT32 NewCapacity) noexcept
    {
        rt::ComPtr<ABI::Windows::Storage::Streams::IBuffer> Created;
        rt::ComPtr<Windows::Storage::Streams::IBufferByteAccess> Access;
        BYTE *NewData = nullptr;
        HRESULT Status = WtCreateBuffer(NewCapacity, false, Created.Put());
        if (SUCCEEDED(Status))
            Status = Created.As(Access);
        if (SUCCEEDED(Status))
            Status = Access->Buffer(&NewData);
        if (FAILED(Status))
            return Status;
        Buffer = std::move(Created);
        Data = NewData;
        Capacity = NewCapacity;
        return S_OK;
    }
};

/* Reverses the bytes of a value when the requested order is not the machine's (little endian) */
template <class T>
inline T
WtOrdered(
    T Value,
    ABI::Windows::Storage::Streams::ByteOrder Order) noexcept
{
    if (Order == ABI::Windows::Storage::Streams::ByteOrder_LittleEndian)
        return Value;
    BYTE *Bytes = reinterpret_cast<BYTE *>(&Value);
    for (size_t Low = 0, High = sizeof(T) - 1; Low < High; Low++, High--)
        std::swap(Bytes[Low], Bytes[High]);
    return Value;
}

/* A Guid in big endian order flips each field, Data4 included as a whole */
template <>
inline GUID
WtOrdered<GUID>(
    GUID Value,
    ABI::Windows::Storage::Streams::ByteOrder Order) noexcept
{
    if (Order == ABI::Windows::Storage::Streams::ByteOrder_LittleEndian)
        return Value;
    Value.Data1 = WtOrdered(Value.Data1, Order);
    Value.Data2 = WtOrdered(Value.Data2, Order);
    Value.Data3 = WtOrdered(Value.Data3, Order);
    for (size_t Low = 0, High = sizeof(Value.Data4) - 1; Low < High; Low++, High--)
        std::swap(Value.Data4[Low], Value.Data4[High]);
    return Value;
}
