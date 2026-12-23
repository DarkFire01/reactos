/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Message string and blob buffers, and the anonymous message stream
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cmcore.hpp"

#include <intrin.h>

namespace cm
{
    namespace
    {
        /* The top three bits of a buffer header tell how it is stored */
        constexpr UINT32 KindMask = 0xE0000000;
        constexpr UINT32 LengthMask = 0x1FFFFFFF;
        constexpr UINT32 HeapString = 0x40000000;
        constexpr UINT32 HeapBlob = 0x60000000;
        constexpr UINT32 StackString = 0x80000000;
        constexpr UINT32 StackBlob = 0xA0000000;

        struct BUFFER
        {
            UINT32 Header;
            volatile LONG Refs;
        };

        struct STACK_BUFFER
        {
            UINT32 Header;
            UINT32 Unused;
            const void *Data;
        };
        static_assert(sizeof(STACK_BUFFER) == 16);

        /* Works out the character count, or fails when it is too long or not terminated */
        HRESULT
        MeasureString(
            _In_ PCWSTR Text,
            _In_ INT32 Count,
            _Out_ UINT32 *Length)
        {
            if (Count >= 0)
            {
                if (Text[Count] != L'\0')
                    return E_INVALIDARG;
                *Length = static_cast<UINT32>(Count);
                return S_OK;
            }
            const size_t Measured = wcslen(Text);
            if (Measured > LengthMask)
                return E_INVALIDARG;
            *Length = static_cast<UINT32>(Measured);
            return S_OK;
        }

        BUFFER *
        AllocateBuffer(
            _In_ UINT32 Kind,
            _In_ SIZE_T Bytes)
        {
            BUFFER *Made = static_cast<BUFFER *>(HeapAlloc(GetProcessHeap(), 0, Bytes));
            if (!Made)
                return nullptr;
            Made->Header = Kind;
            Made->Refs = 1;
            return Made;
        }
    }
}

using namespace cm;

extern "C"
HRESULT
WINAPI
MsgStringCreateShared(
    _In_opt_ PCWSTR Text,
    _In_ INT32 Count,
    _Outptr_result_maybenull_ void **Out)
{
    UINT32 Length;

    if (!Out || Count > static_cast<INT32>(LengthMask))
        return E_INVALIDARG;

    if (Text)
    {
        HRESULT Status = MeasureString(Text, Count, &Length);
        if (FAILED(Status))
            return Status;
    }
    else
    {
        if (Count < 0)
        {
            *Out = nullptr;
            return S_OK;
        }
        Length = static_cast<UINT32>(Count);
    }

    BUFFER *Made = AllocateBuffer(HeapString | Length, static_cast<SIZE_T>(Length) * sizeof(WCHAR) + 12);
    if (!Made)
        return E_OUTOFMEMORY;

    PWSTR Chars = reinterpret_cast<PWSTR>(Made + 1);
    if (Text)
        CopyMemory(Chars, Text, static_cast<SIZE_T>(Length) * sizeof(WCHAR));
    else
        Chars[0] = L'\0';
    Chars[Length] = L'\0';
    *Out = Made;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
MsgBlobCreateShared(
    _In_reads_bytes_opt_(Count) const void *Data,
    _In_ INT32 Count,
    _Outptr_result_maybenull_ void **Out)
{
    if (!Out || Count > static_cast<INT32>(LengthMask))
        return E_INVALIDARG;
    if (Count < 0)
    {
        if (Data)
            return E_INVALIDARG;
        *Out = nullptr;
        return S_OK;
    }

    const UINT32 Length = static_cast<UINT32>(Count);
    BUFFER *Made = AllocateBuffer(HeapBlob | Length, Length ? static_cast<SIZE_T>(Length) + 11 : 12);
    if (!Made)
        return E_OUTOFMEMORY;

    BYTE *Bytes = reinterpret_cast<BYTE *>(Made + 1);
    if (Data)
        CopyMemory(Bytes, Data, Length);
    else
        Bytes[0] = 0;
    *Out = Made;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
MsgStringCreateStack(
    _In_opt_ PCWSTR Text,
    _In_ INT32 Count,
    _Out_ void *Storage,
    _Outptr_result_maybenull_ void **Out)
{
    UINT32 Length;

    if (!Storage || !Out || Count > static_cast<INT32>(LengthMask))
        return E_INVALIDARG;

    STACK_BUFFER *Target = static_cast<STACK_BUFFER *>(Storage);
    if (!Text)
    {
        if (Count > 0)
            return E_INVALIDARG;
        Target->Header = 0;
        *Out = nullptr;
        return S_OK;
    }

    HRESULT Status = MeasureString(Text, Count, &Length);
    if (FAILED(Status))
        return Status;
    Target->Header = StackString | Length;
    Target->Data = Text;
    *Out = Target;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
MsgBlobCreateStack(
    _In_reads_bytes_opt_(Count) const void *Data,
    _In_ INT32 Count,
    _Out_ void *Storage,
    _Outptr_result_maybenull_ void **Out)
{
    if (!Storage || !Out || Count > static_cast<INT32>(LengthMask))
        return E_INVALIDARG;

    STACK_BUFFER *Target = static_cast<STACK_BUFFER *>(Storage);
    if (!Data)
    {
        if (Count > 0)
            return E_INVALIDARG;
        Target->Header = 0;
        *Out = nullptr;
        return S_OK;
    }
    if (Count < 0)
        return E_INVALIDARG;

    Target->Header = StackBlob | static_cast<UINT32>(Count);
    Target->Data = Data;
    *Out = Target;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
MsgBufferShare(
    _In_opt_ void *Buffer,
    _Outptr_result_maybenull_ void **Out)
{
    if (!Out)
        return E_INVALIDARG;
    if (!Buffer)
    {
        *Out = nullptr;
        return S_OK;
    }

    const UINT32 Header = *static_cast<const UINT32 *>(Buffer);
    switch (Header & KindMask)
    {
        case HeapString:
        case HeapBlob:
            InterlockedIncrement(&static_cast<BUFFER *>(Buffer)->Refs);
            *Out = Buffer;
            return S_OK;

        case StackString:
        {
            const STACK_BUFFER *Source = static_cast<const STACK_BUFFER *>(Buffer);
            return MsgStringCreateShared(static_cast<PCWSTR>(Source->Data), static_cast<INT32>(Header & LengthMask), Out);
        }

        case StackBlob:
        {
            const STACK_BUFFER *Source = static_cast<const STACK_BUFFER *>(Buffer);
            return MsgBlobCreateShared(Source->Data, static_cast<INT32>(Header & LengthMask), Out);
        }
    }
    return E_INVALIDARG;
}

extern "C"
VOID
WINAPI
MsgRelease(
    _In_opt_ void *Buffer)
{
    if (!Buffer)
        return;

    UINT32 *Header = static_cast<UINT32 *>(Buffer);
    switch (*Header & KindMask)
    {
        case HeapString:
        case HeapBlob:
            if (InterlockedDecrement(&static_cast<BUFFER *>(Buffer)->Refs) == 0)
            {
                *Header = 0;
                HeapFree(GetProcessHeap(), 0, Buffer);
            }
            break;

        case StackString:
        case StackBlob:
            *Header = 0;
            break;
    }
}

/* Anonymous stream: posts to an endpoint of this process from any thread */

namespace cm
{
    namespace
    {
        HRESULT
        PostAnonymous(
            _In_ UINT64 Handle,
            _In_reads_bytes_opt_(Size) const void *Data,
            _In_ UINT32 Size)
        {
            if (!Handle)
                return Result(RInvalidHandle);
            if (!Data && Size)
                return E_POINTER;

            Ref<Link> Peer = FindLink(HandleLink(Handle));
            if (!Peer || !Peer->Local || Peer->Local->Stopped())
                return Result(RInvalidHandle);

            Context *Target = Peer->Local.Get();
            {
                Hold Guard(Target->Guard());
                const UCHAR Kind = Target->SlotKind(Handle);
                if (Kind == SlotThunk)
                    return Result(RInvalidDestination);
                if (Kind != SlotEndpoint)
                    return Result(RInvalidHandle);
            }

            Packet Message;
            Message.Target = Handle;
            Message.SenderProcess = GetCurrentProcessId();
            Message.SenderThread = GetCurrentThreadId();
            if (Size)
            {
                const BYTE *Bytes = static_cast<const BYTE *>(Data);
                Message.Data.assign(Bytes, Bytes + Size);
            }
            Target->Deliver(std::move(Message), LNormal);
            return S_OK;
        }

        class AnonymousStream final : public IStream64
        {
        public:
            ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
            ULONG STDMETHODCALLTYPE Release() override { return 1; }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Stream))
                {
                    *Out = static_cast<IStream64 *>(this);
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT64 Handle,
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size) override
            {
                return PostAnonymous(Handle, Data, Size);
            }
        };

        class AnonymousStreamV1 final : public IStream32
        {
        public:
            ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
            ULONG STDMETHODCALLTYPE Release() override { return 1; }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Stream))
                {
                    *Out = static_cast<IStream32 *>(this);
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT32 Handle,
                _In_reads_bytes_opt_(Size) void *Data,
                _In_ UINT32 Size) override
            {
                return PostAnonymous(HandleFromV1(Handle), Data, Size);
            }
        };

        AnonymousStream Stream;
        AnonymousStreamV1 StreamV1;
    }
}

/* Hands out a process singleton without a reference, as Windows does */
extern "C"
HRESULT
WINAPI
CoreUICreateAnonymousStream(
    _Outptr_ IUnknown **Out)
{
    if (CallerGeneration(_ReturnAddress()) == Gen::V1)
        *Out = &StreamV1;
    else
        *Out = &Stream;
    return S_OK;
}
