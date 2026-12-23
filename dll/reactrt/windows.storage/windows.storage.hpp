/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of windows.storage.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.storage.streams.h>
#include <robuffer.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/async.hpp>

namespace wf = ABI::Windows::Foundation;
namespace ws = ABI::Windows::Storage;
namespace wss = ABI::Windows::Storage::Streams;
using Windows::Storage::Streams::IBufferByteAccess;

using WsReadOperation = wf::IAsyncOperationWithProgress<wss::IBuffer *, UINT32>;
using WsWriteOperation = wf::IAsyncOperationWithProgress<UINT32, UINT32>;
using WsFlushOperation = wf::IAsyncOperation<bool>;
using WsCopyOperation = wf::IAsyncOperationWithProgress<UINT64, UINT64>;
using WsOpenOperation = wf::IAsyncOperation<wss::IRandomAccessStreamWithContentType *>;

template <>
struct rt::InterfaceName<WsReadOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>";
};

template <>
struct rt::InterfaceName<WsWriteOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperationWithProgress`2<UInt32, UInt32>";
};

template <>
struct rt::InterfaceName<WsFlushOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

template <>
struct rt::InterfaceName<WsCopyOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperationWithProgress`2<UInt64, UInt64>";
};

template <>
struct rt::InterfaceName<WsOpenOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IRandomAccessStreamWithContentType>";
};

/* Hands out the IStream a stream object is built over; the IID is the one Windows answers for the same purpose */
struct __declspec(uuid("cad51ef4-a93a-4cb6-b531-322d67a7920b")) __declspec(novtable) IWsUnderlyingStream : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetStream(IStream **Stream) = 0;
};

/* Factories, one per activatable class */
HRESULT WsCreateInMemoryStreamFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreateRandomAccessStreamFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreateStreamReferenceFactory(IActivationFactory **Factory) noexcept;

/* An IRandomAccessStream over Stream; Options is a BSOS_OPTIONS value */
HRESULT
WsCreateRandomAccessStreamOverStream(
    _In_ IStream *Stream,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept;

/* An IStream over a random access stream, or the stream it was built over when it has one */
HRESULT
WsCreateStreamOverRandomAccessStream(
    _In_ IUnknown *Object,
    _In_ REFIID Iid,
    _Outptr_ void **Stream) noexcept;

/* A growable IStream in memory */
HRESULT
WsCreateMemoryStream(
    _Outptr_ IStream **Stream) noexcept;

/* An IBuffer over memory the caller keeps alive while the buffer is in use */
HRESULT
WsCreateBufferOver(
    _In_ BYTE *Data,
    _In_ UINT32 Capacity,
    _In_ UINT32 Length,
    _Outptr_ wss::IBuffer **Buffer) noexcept;

/* Reads into Data and blocks until done; S_FALSE when fewer than Count bytes came back */
HRESULT
WsSyncRead(
    _In_ wss::IInputStream *Stream,
    _Out_writes_bytes_to_(Count, *Read) BYTE *Data,
    _In_ UINT32 Count,
    _Out_ UINT32 *Read) noexcept;

HRESULT
WsSyncWrite(
    _In_ wss::IOutputStream *Stream,
    _In_reads_bytes_(Count) const BYTE *Data,
    _In_ UINT32 Count,
    _Out_ UINT32 *Written) noexcept;

/* Closes Object through IClosable, if it has one */
VOID
WsCloseObject(
    _In_opt_ IUnknown *Object) noexcept;

/* Reports a bad argument by name and hands back Error */
HRESULT
WsReportError(
    _In_ HRESULT Error,
    _In_z_ PCWSTR Message) noexcept;

/*
 * An interface any thread can use. An agile object is kept as it is; anything else goes through an
 * agile reference, so each Get hands out the object or a proxy for the caller's apartment.
 */
template <class I>
class WsAgile
{
public:
    HRESULT
    Set(
        _In_opt_ I *Object) noexcept
    {
        m_Direct.Reset();
        m_Reference.Reset();
        if (!Object)
            return S_OK;

        rt::ComPtr<IUnknown> Agile;
        if (SUCCEEDED(Object->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
        {
            m_Direct = Object;
            return S_OK;
        }
        return RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(I), Object, m_Reference.Put());
    }

    HRESULT
    Get(
        _Outptr_result_maybenull_ I **Object) const noexcept
    {
        *Object = nullptr;
        if (m_Direct)
            return m_Direct.CopyTo(Object);
        if (m_Reference)
            return m_Reference->Resolve(__uuidof(I), reinterpret_cast<void **>(Object));
        return S_OK;
    }

    explicit operator bool() const noexcept { return m_Direct || m_Reference; }

private:
    rt::ComPtr<I> m_Direct;
    rt::ComPtr<IAgileReference> m_Reference;
};

/* Work queued to the thread pool, run in the multithreaded apartment with the module held loaded */
template <class Work>
struct WsQueuedWork
{
    HMODULE Module;
    Work Callable;
};

template <class Work>
VOID
CALLBACK
WsRunQueuedWork(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _In_ PVOID Context)
{
    WsQueuedWork<Work> *Queued = static_cast<WsQueuedWork<Work> *>(Context);
    const HMODULE Module = Queued->Module;
    const HRESULT Apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    Queued->Callable();
    delete Queued;
    if (SUCCEEDED(Apartment))
        CoUninitialize();
    if (Module)
        FreeLibraryWhenCallbackReturns(Instance, Module);
}

template <class Work>
HRESULT
WsQueue(
    _In_ Work &&Callable) noexcept
{
    using Item = WsQueuedWork<std::decay_t<Work>>;

    Item *Queued = new (std::nothrow) Item{ nullptr, std::forward<Work>(Callable) };
    if (!Queued)
        return E_OUTOFMEMORY;

    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&WsRunQueuedWork<std::decay_t<Work>>), &Queued->Module);
    if (TrySubmitThreadpoolCallback(&WsRunQueuedWork<std::decay_t<Work>>, Queued, nullptr))
        return S_OK;

    const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
    if (Queued->Module)
        FreeLibrary(Queued->Module);
    delete Queued;
    return FAILED(Status) ? Status : E_FAIL;
}

/* COWAIT_DISPATCH_CALLS, which this objbase.h does not list yet */
constexpr DWORD WsWaitDispatchCalls = 0x8;

/*
 * Blocks until Pending finishes, still dispatching COM calls to this apartment. Anything but
 * completion hands back the operation's error, and a canceled operation reads as ERROR_CANCELLED.
 */
template <class Operation>
HRESULT
WsWait(
    _In_ Operation *Pending) noexcept
{
    using Handler = typename rt::AsyncTraits<Operation>::Handler;

    HANDLE Event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Event)
        return HRESULT_FROM_WIN32(GetLastError());

    auto Done = rt::MakeDelegate<Handler>([Event](Operation *, wf::AsyncStatus) -> HRESULT {
        SetEvent(Event);
        return S_OK;
    });
    HRESULT Status = Done ? Pending->put_Completed(Done.Get()) : E_OUTOFMEMORY;
    if (SUCCEEDED(Status))
    {
        DWORD Index = 0;
        Status = CoWaitForMultipleHandles(WsWaitDispatchCalls, INFINITE, 1, &Event, &Index);
    }
    CloseHandle(Event);
    if (FAILED(Status))
        return Status;

    rt::ComPtr<wf::IAsyncInfo> Info;
    Status = Pending->QueryInterface(__uuidof(wf::IAsyncInfo), Info.PutVoid());
    if (FAILED(Status))
        return Status;

    wf::AsyncStatus Outcome = wf::AsyncStatus_Started;
    Status = Info->get_Status(&Outcome);
    if (FAILED(Status) || Outcome == wf::AsyncStatus_Completed)
        return Status;

    HRESULT Error = S_OK;
    Info->get_ErrorCode(&Error);
    if (SUCCEEDED(Error))
        Error = Outcome == wf::AsyncStatus_Canceled ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_FAIL;
    return Error;
}
