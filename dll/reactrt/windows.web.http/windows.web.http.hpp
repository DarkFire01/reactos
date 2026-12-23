/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared declarations of windows.web.http.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>
#include <winhttp.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>
#include <windows.web.http.h>
#include <robuffer.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rt/abi.hpp>
#include <rt/async.hpp>
#include <rt/collections.hpp>
#include <rt/event.hpp>
#include <rt/foundation.hpp>
#include <rt/module.hpp>
#include <rt/object.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wss = ABI::Windows::Storage::Streams;
namespace wwh = ABI::Windows::Web::Http;
namespace wwhf = ABI::Windows::Web::Http::Filters;
namespace wwhh = ABI::Windows::Web::Http::Headers;
namespace wscc = ABI::Windows::Security::Cryptography::Certificates;

using HttpResponseOperation = wf::IAsyncOperationWithProgress<wwh::HttpResponseMessage *, wwh::HttpProgress>;
using HttpStringOperation = wf::IAsyncOperationWithProgress<HSTRING, wwh::HttpProgress>;
using HttpBufferOperation = wf::IAsyncOperationWithProgress<wss::IBuffer *, wwh::HttpProgress>;
using HttpStreamOperation = wf::IAsyncOperationWithProgress<wss::IInputStream *, wwh::HttpProgress>;
using HttpRequestResultOperation = wf::IAsyncOperationWithProgress<wwh::HttpRequestResult *, wwh::HttpProgress>;
using HttpGetStringResultOperation = wf::IAsyncOperationWithProgress<wwh::HttpGetStringResult *, wwh::HttpProgress>;
using HttpGetBufferResultOperation = wf::IAsyncOperationWithProgress<wwh::HttpGetBufferResult *, wwh::HttpProgress>;
using HttpGetStreamResultOperation = wf::IAsyncOperationWithProgress<wwh::HttpGetInputStreamResult *, wwh::HttpProgress>;
using ContentLengthOperation = wf::IAsyncOperationWithProgress<UINT64, UINT64>;
using ContentStringOperation = wf::IAsyncOperationWithProgress<HSTRING, UINT64>;
using ContentBufferOperation = wf::IAsyncOperationWithProgress<wss::IBuffer *, UINT64>;
using ContentStreamOperation = wf::IAsyncOperationWithProgress<wss::IInputStream *, UINT64>;
using StreamReadOperation = wf::IAsyncOperationWithProgress<wss::IBuffer *, UINT32>;
using StreamWriteOperation = wf::IAsyncOperationWithProgress<UINT32, UINT32>;
using HeaderPair = wfc::IKeyValuePair<HSTRING, HSTRING>;
using NameValueVector = wfc::IVector<wwhh::HttpNameValueHeaderValue *>;
using CertificateErrorVector = wfc::IVector<wscc::ChainValidationResult>;
using Windows::Storage::Streams::IBufferByteAccess;

#define HTTP_ASYNC_NAME(Result, Progress) L"Windows.Foundation.IAsyncOperationWithProgress`2<" Result L", " Progress L">"

namespace rt
{
    template <>
    struct InterfaceName<HttpResponseOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Web.Http.HttpResponseMessage", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpStringOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"String", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpBufferOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Storage.Streams.IBuffer", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpStreamOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Storage.Streams.IInputStream", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpRequestResultOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Web.Http.HttpRequestResult", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpGetStringResultOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Web.Http.HttpGetStringResult", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpGetBufferResultOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Web.Http.HttpGetBufferResult", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<HttpGetStreamResultOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Web.Http.HttpGetInputStreamResult", L"Windows.Web.Http.HttpProgress");
    };

    template <>
    struct InterfaceName<ContentLengthOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"UInt64", L"UInt64");
    };

    template <>
    struct InterfaceName<ContentStringOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"String", L"UInt64");
    };

    template <>
    struct InterfaceName<ContentBufferOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Storage.Streams.IBuffer", L"UInt64");
    };

    template <>
    struct InterfaceName<ContentStreamOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Storage.Streams.IInputStream", L"UInt64");
    };

    template <>
    struct InterfaceName<StreamReadOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"Windows.Storage.Streams.IBuffer", L"UInt32");
    };

    template <>
    struct InterfaceName<StreamWriteOperation>
    {
        static constexpr const wchar_t *Value = HTTP_ASYNC_NAME(L"UInt32", L"UInt32");
    };

    template <>
    struct InterfaceName<HeaderPair>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IKeyValuePair`2<String, String>";
    };

    template <>
    struct InterfaceName<wfc::IIterator<HeaderPair *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>";
    };

    template <>
    struct InterfaceName<wfc::IMapView<HSTRING, HSTRING>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IMapView`2<String, String>";
    };

    template <>
    struct InterfaceName<NameValueVector>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVector`1<Windows.Web.Http.Headers.HttpNameValueHeaderValue>";
    };

    template <>
    struct InterfaceName<wfc::IVectorView<wwhh::HttpNameValueHeaderValue *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Web.Http.Headers.HttpNameValueHeaderValue>";
    };

    template <>
    struct InterfaceName<wfc::IIterator<wwhh::HttpNameValueHeaderValue *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.Headers.HttpNameValueHeaderValue>";
    };

    template <>
    struct InterfaceName<CertificateErrorVector>
    {
        static constexpr const wchar_t *Value =
            L"Windows.Foundation.Collections.IVector`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>";
    };

    template <>
    struct InterfaceName<wfc::IVectorView<wscc::ChainValidationResult>>
    {
        static constexpr const wchar_t *Value =
            L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>";
    };

    template <>
    struct InterfaceName<wfc::IIterator<wscc::ChainValidationResult>>
    {
        static constexpr const wchar_t *Value =
            L"Windows.Foundation.Collections.IIterator`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>";
    };
}

/* HRESULT of a response whose status code is not a success, ORed with the status */
inline constexpr HRESULT HttpStatusErrorBase = static_cast<HRESULT>(0x80190000);

/* Body bytes read from a stream per request */
inline constexpr UINT32 HttpReadChunk = 64 * 1024;

/* What a header collection belongs to, which decides the names it refuses */
enum class HeaderOwner
{
    Request,
    Response,
    Content
};

/* Helpers, util.cpp */

HRESULT
HttpOriginate(
    _In_ HRESULT Status,
    _In_opt_ PCWSTR Parameter);

bool
HttpIsToken(
    _In_ std::wstring_view Text);

bool
HttpIsValueText(
    _In_ std::wstring_view Text);

bool
HttpEqualsNoCase(
    _In_ std::wstring_view Left,
    _In_ std::wstring_view Right);

std::wstring_view
HttpTrim(
    _In_ std::wstring_view Text);

HRESULT
HttpCreateBuffer(
    _In_ UINT32 Capacity,
    _COM_Outptr_ wss::IBuffer **Buffer);

HRESULT
HttpCopyToBuffer(
    _In_reads_bytes_(Length) const BYTE *Data,
    _In_ UINT32 Length,
    _COM_Outptr_ wss::IBuffer **Buffer);

HRESULT
HttpBufferBytes(
    _In_ wss::IBuffer *Buffer,
    _Outptr_ BYTE **Bytes);

HRESULT
HttpBoxUInt64(
    _In_ UINT64 Value,
    _COM_Outptr_ wf::IReference<UINT64> **Box);

HRESULT
HttpBoxUInt32(
    _In_ UINT32 Value,
    _COM_Outptr_ wf::IReference<UINT32> **Box);

HRESULT
HttpBoxDateTime(
    _In_ wf::DateTime Value,
    _COM_Outptr_ wf::IReference<wf::DateTime> **Box);

HRESULT
HttpBoxTimeSpan(
    _In_ wf::TimeSpan Value,
    _COM_Outptr_ wf::IReference<wf::TimeSpan> **Box);

HRESULT
HttpCreateUri(
    _In_ std::wstring_view Text,
    _COM_Outptr_ wf::IUriRuntimeClass **Uri);

HRESULT
HttpUriText(
    _In_ wf::IUriRuntimeClass *Uri,
    _Out_ std::wstring &Text);

std::wstring
HttpClassName(
    _In_opt_ IUnknown *Object);

HRESULT
HttpObjectText(
    _In_opt_ IUnknown *Object,
    _Out_ std::wstring &Text);

bool
HttpParseDate(
    _In_ std::wstring_view Text,
    _Out_ wf::DateTime *Value);

std::wstring
HttpFormatDate(
    _In_ wf::DateTime Value);

bool
HttpParseNumber(
    _In_ std::wstring_view Text,
    _In_ UINT64 Limit,
    _Out_ UINT64 *Value);

bool
HttpDecodeBase64(
    _In_ std::wstring_view Text,
    _Out_ std::vector<BYTE> &Bytes);

std::wstring
HttpEncodeBase64(
    _In_reads_bytes_(Length) const BYTE *Data,
    _In_ UINT32 Length);

HRESULT
HttpQueueWork(
    _In_ std::function<void()> Work);

/* Blocks a worker thread until an asynchronous operation finishes; never call it from a single-threaded apartment */
template <class Interface>
HRESULT
HttpAwait(
    _In_ Interface *Operation,
    _Out_ typename rt::AsyncTraits<Interface>::Result *Result)
{
    using Handler = typename rt::AsyncTraits<Interface>::Handler;

    *Result = typename rt::AsyncTraits<Interface>::Result();
    HANDLE Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Done)
        return HRESULT_FROM_WIN32(GetLastError());

    auto Callback = rt::MakeDelegate<Handler>([Done](Interface *, wf::AsyncStatus) -> HRESULT
    {
        SetEvent(Done);
        return S_OK;
    });
    HRESULT Status = Callback ? Operation->put_Completed(Callback.Get()) : E_OUTOFMEMORY;
    if (SUCCEEDED(Status))
        WaitForSingleObject(Done, INFINITE);
    CloseHandle(Done);
    if (FAILED(Status))
        return Status;

    rt::ComPtr<wf::IAsyncInfo> Info;
    Status = Operation->QueryInterface(__uuidof(wf::IAsyncInfo), Info.PutVoid());
    if (FAILED(Status))
        return Status;
    wf::AsyncStatus State = wf::AsyncStatus_Started;
    Info->get_Status(&State);
    if (State == wf::AsyncStatus_Canceled)
        return E_ABORT;
    if (State == wf::AsyncStatus_Error)
    {
        HRESULT Error = E_FAIL;
        Info->get_ErrorCode(&Error);
        return Error;
    }
    return Operation->GetResults(Result);
}

/* Unique ids for asynchronous operations, as WRL hands them out */
inline std::atomic<UINT32> HttpNextOperationId{ 1 };

/*
 * An IAsyncOperationWithProgress completed by its producer. Cancel moves a running operation to
 * Canceled, runs the producer's cancel hook and fires the completed handler at once; whatever the
 * producer reports afterwards is dropped.
 */
template <class Interface>
class HttpOperation final : public rt::Object<HttpOperation<Interface>, Interface, wf::IAsyncInfo>
{
    using Traits = rt::AsyncTraits<Interface>;
    using Handler = typename Traits::Handler;
    using Progress = typename Traits::Progress;
    using Result = typename Traits::Result;
    using ProgressValue = typename wf::Internal::GetAbiType<typename Progress::TProgress_complex>::type;

    enum class State
    {
        Started = wf::AsyncStatus_Started,
        Completed = wf::AsyncStatus_Completed,
        Canceled = wf::AsyncStatus_Canceled,
        Error = wf::AsyncStatus_Error,
        Closed = 4
    };

public:
    static const wchar_t *ClassName() { return rt::InterfaceName<Interface>::Value; }

    void
    SetCancelHook(
        _In_ std::function<void()> Hook)
    {
        std::scoped_lock Lock(m_Lock);
        m_CancelHook = std::move(Hook);
    }

    bool
    Running()
    {
        std::scoped_lock Lock(m_Lock);
        return m_State == State::Started;
    }

    void
    Complete(
        _In_ Result Value)
    {
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State != State::Started)
                return;
            if (FAILED(rt::Abi<Result>::Store(Value, m_Result)))
            {
                m_Error = E_OUTOFMEMORY;
                m_State = State::Error;
            }
            else
            {
                m_State = State::Completed;
            }
            m_CancelHook = nullptr;
        }
        Fire();
    }

    void
    Fail(
        _In_ HRESULT Error)
    {
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State != State::Started)
                return;
            m_Error = Error;
            m_State = State::Error;
            m_CancelHook = nullptr;
        }
        Fire();
    }

    void
    ReportProgress(
        _In_ ProgressValue Value)
    {
        rt::ComPtr<Progress> Callback;
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State != State::Started)
                return;
            Callback = m_Progress;
        }
        if (Callback)
            Callback->Invoke(this, Value);
    }

    STDMETHODIMP
    put_Progress(
        _In_opt_ Progress *Callback) override
    {
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Closed)
            return E_ILLEGAL_METHOD_CALL;
        m_Progress = Callback;
        return S_OK;
    }

    STDMETHODIMP
    get_Progress(
        _COM_Outptr_result_maybenull_ Progress **Callback) override
    {
        if (!Callback)
            return E_POINTER;
        *Callback = nullptr;
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Closed)
            return E_ILLEGAL_METHOD_CALL;
        return m_Progress.CopyTo(Callback);
    }

    STDMETHODIMP
    put_Completed(
        _In_opt_ Handler *Callback) override
    {
        bool Done;
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State == State::Closed)
                return E_ILLEGAL_METHOD_CALL;
            if (m_Assigned)
                return E_ILLEGAL_DELEGATE_ASSIGNMENT;
            m_Assigned = true;
            m_Handler = Callback;
            Done = m_State != State::Started;
        }
        if (Done)
            Fire();
        return S_OK;
    }

    STDMETHODIMP
    get_Completed(
        _COM_Outptr_result_maybenull_ Handler **Callback) override
    {
        if (!Callback)
            return E_POINTER;
        *Callback = nullptr;
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Closed)
            return E_ILLEGAL_METHOD_CALL;
        return m_Handler.CopyTo(Callback);
    }

    STDMETHODIMP
    GetResults(
        _Out_ Result *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Result();
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Error)
            return m_Error;
        if (m_State != State::Completed)
            return E_ILLEGAL_METHOD_CALL;
        return rt::Abi<Result>::CopyOut(m_Result, Out);
    }

    STDMETHODIMP
    get_Id(
        _Out_ UINT32 *Id) override
    {
        if (!Id)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        *Id = m_Id;
        return m_State == State::Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    }

    STDMETHODIMP
    get_Status(
        _Out_ wf::AsyncStatus *Status) override
    {
        if (!Status)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Closed)
        {
            *Status = wf::AsyncStatus_Started;
            return E_ILLEGAL_METHOD_CALL;
        }
        *Status = static_cast<wf::AsyncStatus>(m_State);
        return S_OK;
    }

    STDMETHODIMP
    get_ErrorCode(
        _Out_ HRESULT *Error) override
    {
        if (!Error)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Closed)
        {
            *Error = E_ILLEGAL_METHOD_CALL;
            return E_ILLEGAL_METHOD_CALL;
        }
        if (m_State == State::Canceled)
            *Error = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        else
            *Error = m_State == State::Error ? m_Error : S_OK;
        return S_OK;
    }

    STDMETHODIMP
    Cancel() override
    {
        std::function<void()> Hook;
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State != State::Started)
                return m_State == State::Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
            m_State = State::Canceled;
            Hook = std::move(m_CancelHook);
            m_CancelHook = nullptr;
        }
        if (Hook)
            Hook();
        Fire();
        return S_OK;
    }

    STDMETHODIMP
    Close() override
    {
        std::scoped_lock Lock(m_Lock);
        if (m_State == State::Started)
            return E_ILLEGAL_STATE_CHANGE;
        m_State = State::Closed;
        return S_OK;
    }

private:
    void
    Fire()
    {
        rt::ComPtr<Handler> Callback;
        wf::AsyncStatus Status;
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_Handler || m_Fired)
                return;
            m_Fired = true;
            Callback = std::move(m_Handler);
            m_Handler.Reset();
            Status = static_cast<wf::AsyncStatus>(m_State);
        }
        Callback->Invoke(this, Status);
    }

    std::mutex m_Lock;
    State m_State = State::Started;
    HRESULT m_Error = S_OK;
    UINT32 m_Id = HttpNextOperationId.fetch_add(1);
    typename rt::Abi<Result>::Storage m_Result{};
    rt::ComPtr<Handler> m_Handler;
    rt::ComPtr<Progress> m_Progress;
    std::function<void()> m_CancelHook;
    bool m_Assigned = false;
    bool m_Fired = false;
};

/* Makes an operation and hands its interface out; Op stays valid for the producer */
template <class Interface>
HRESULT
HttpStartOperation(
    _Out_ rt::ComPtr<HttpOperation<Interface>> &Op,
    _COM_Outptr_ Interface **Out)
{
    *Out = nullptr;
    Op = rt::Make<HttpOperation<Interface>>();
    if (!Op)
        return E_OUTOFMEMORY;
    Op->AddRef();
    *Out = Op.Get();
    return S_OK;
}

/*
 * IVector of values or objects with the iteration rules of the Windows collections: views and
 * iterators are snapshots taken when they are made.
 */
template <class T>
class HttpVectorView;

template <class T>
class HttpVectorIterator final : public rt::Object<HttpVectorIterator<T>, wfc::IIterator<T>>
{
    using Element = typename wf::Internal::GetAbiType<typename wfc::IIterator<T>::T_complex>::type;
    using Storage = typename rt::Abi<Element>::Storage;

public:
    static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IIterator<T>>::Value; }

    explicit HttpVectorIterator(
        _In_ std::shared_ptr<const std::vector<Storage>> Items) : m_Items(std::move(Items))
    {
    }

    STDMETHODIMP
    get_Current(
        _Out_ Element *Current) override
    {
        if (!Current)
            return E_POINTER;
        *Current = Element();
        if (m_Index >= m_Items->size())
            return E_BOUNDS;
        return rt::Abi<Element>::CopyOut((*m_Items)[m_Index], Current);
    }

    STDMETHODIMP
    get_HasCurrent(
        _Out_ boolean *HasCurrent) override
    {
        if (!HasCurrent)
            return E_POINTER;
        *HasCurrent = m_Index < m_Items->size();
        return S_OK;
    }

    STDMETHODIMP
    MoveNext(
        _Out_ boolean *HasCurrent) override
    {
        if (!HasCurrent)
            return E_POINTER;
        *HasCurrent = FALSE;
        if (m_Index >= m_Items->size())
            return E_BOUNDS;
        *HasCurrent = ++m_Index < m_Items->size();
        return S_OK;
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) Element *Items,
        _Out_ UINT32 *Actual) override
    {
        if (!Actual || (Capacity && !Items))
            return E_POINTER;
        *Actual = 0;
        while (*Actual < Capacity && m_Index < m_Items->size())
        {
            rt::Abi<Element>::CopyOut((*m_Items)[m_Index++], &Items[*Actual]);
            ++*Actual;
        }
        return S_OK;
    }

private:
    std::shared_ptr<const std::vector<Storage>> m_Items;
    size_t m_Index = 0;
};

template <class T>
HRESULT
HttpVectorItemIndex(
    _In_ const std::vector<typename rt::Abi<T>::Storage> &Items,
    _In_ T Value,
    _Out_ UINT32 *Index,
    _Out_ boolean *Found)
{
    *Index = 0;
    *Found = FALSE;
    for (size_t Position = 0; Position < Items.size(); Position++)
    {
        if (rt::Abi<T>::Borrow(Items[Position]) == Value)
        {
            *Index = static_cast<UINT32>(Position);
            *Found = TRUE;
            break;
        }
    }
    return S_OK;
}

template <class T>
class HttpVectorView final : public rt::Object<HttpVectorView<T>, wfc::IVectorView<T>, wfc::IIterable<T>>
{
    using Element = typename wf::Internal::GetAbiType<typename wfc::IIterator<T>::T_complex>::type;
    using Storage = typename rt::Abi<Element>::Storage;

public:
    static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IVectorView<T>>::Value; }

    explicit HttpVectorView(
        _In_ std::shared_ptr<const std::vector<Storage>> Items) : m_Items(std::move(Items))
    {
    }

    STDMETHODIMP
    GetAt(
        _In_ UINT32 Index,
        _Out_ Element *Item) override
    {
        if (!Item)
            return E_POINTER;
        *Item = Element();
        if (Index >= m_Items->size())
            return E_BOUNDS;
        return rt::Abi<Element>::CopyOut((*m_Items)[Index], Item);
    }

    STDMETHODIMP
    get_Size(
        _Out_ UINT32 *Size) override
    {
        if (!Size)
            return E_POINTER;
        *Size = static_cast<UINT32>(m_Items->size());
        return S_OK;
    }

    STDMETHODIMP
    IndexOf(
        _In_ Element Value,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found) override
    {
        if (!Index || !Found)
            return E_POINTER;
        return HttpVectorItemIndex<Element>(*m_Items, Value, Index, Found);
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) Element *Items,
        _Out_ UINT32 *Actual) override
    {
        if (!Actual || (Capacity && !Items))
            return E_POINTER;
        *Actual = 0;
        if (Start > m_Items->size())
            return E_BOUNDS;
        while (*Actual < Capacity && Start + *Actual < m_Items->size())
        {
            rt::Abi<Element>::CopyOut((*m_Items)[Start + *Actual], &Items[*Actual]);
            ++*Actual;
        }
        return S_OK;
    }

    STDMETHODIMP
    First(
        _COM_Outptr_ wfc::IIterator<T> **Iterator) override
    {
        if (!Iterator)
            return E_POINTER;
        return rt::MakeAs<wfc::IIterator<T>>(new (std::nothrow) HttpVectorIterator<T>(m_Items), Iterator);
    }

private:
    std::shared_ptr<const std::vector<Storage>> m_Items;
};

template <class T>
class HttpVector final : public rt::Object<HttpVector<T>, wfc::IVector<T>, wfc::IIterable<T>>
{
    using Element = typename wf::Internal::GetAbiType<typename wfc::IIterator<T>::T_complex>::type;
    using Storage = typename rt::Abi<Element>::Storage;

public:
    static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IVector<T>>::Value; }

    /* A copy of the items, for owners that read the whole list */
    std::vector<Storage>
    Items()
    {
        std::scoped_lock Lock(m_Lock);
        return m_Items;
    }

    STDMETHODIMP
    GetAt(
        _In_ UINT32 Index,
        _Out_ Element *Item) override
    {
        if (!Item)
            return E_POINTER;
        *Item = Element();
        std::scoped_lock Lock(m_Lock);
        if (Index >= m_Items.size())
            return E_BOUNDS;
        return rt::Abi<Element>::CopyOut(m_Items[Index], Item);
    }

    STDMETHODIMP
    get_Size(
        _Out_ UINT32 *Size) override
    {
        if (!Size)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        *Size = static_cast<UINT32>(m_Items.size());
        return S_OK;
    }

    STDMETHODIMP
    GetView(
        _COM_Outptr_ wfc::IVectorView<T> **View) override
    {
        if (!View)
            return E_POINTER;
        *View = nullptr;
        std::shared_ptr<const std::vector<Storage>> Snapshot;
        if (FAILED(TakeSnapshot(Snapshot)))
            return E_OUTOFMEMORY;
        return rt::MakeAs<wfc::IVectorView<T>>(new (std::nothrow) HttpVectorView<T>(std::move(Snapshot)), View);
    }

    STDMETHODIMP
    IndexOf(
        _In_ Element Value,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found) override
    {
        if (!Index || !Found)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        return HttpVectorItemIndex<Element>(m_Items, Value, Index, Found);
    }

    STDMETHODIMP
    SetAt(
        _In_ UINT32 Index,
        _In_ Element Item) override
    {
        std::scoped_lock Lock(m_Lock);
        if (Index >= m_Items.size())
            return E_BOUNDS;
        return rt::Abi<Element>::Store(Item, m_Items[Index]);
    }

    STDMETHODIMP
    InsertAt(
        _In_ UINT32 Index,
        _In_ Element Item) override
    {
        std::scoped_lock Lock(m_Lock);
        if (Index > m_Items.size())
            return E_BOUNDS;
        try
        {
            Storage Slot{};
            rt::Abi<Element>::Store(Item, Slot);
            m_Items.insert(m_Items.begin() + Index, std::move(Slot));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    RemoveAt(
        _In_ UINT32 Index) override
    {
        std::scoped_lock Lock(m_Lock);
        if (Index >= m_Items.size())
            return E_BOUNDS;
        m_Items.erase(m_Items.begin() + Index);
        return S_OK;
    }

    STDMETHODIMP
    Append(
        _In_ Element Item) override
    {
        std::scoped_lock Lock(m_Lock);
        try
        {
            Storage Slot{};
            rt::Abi<Element>::Store(Item, Slot);
            m_Items.push_back(std::move(Slot));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    RemoveAtEnd() override
    {
        std::scoped_lock Lock(m_Lock);
        if (m_Items.empty())
            return E_BOUNDS;
        m_Items.pop_back();
        return S_OK;
    }

    STDMETHODIMP
    Clear() override
    {
        std::scoped_lock Lock(m_Lock);
        m_Items.clear();
        return S_OK;
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) Element *Items,
        _Out_ UINT32 *Actual) override
    {
        if (!Actual || (Capacity && !Items))
            return E_POINTER;
        *Actual = 0;
        std::scoped_lock Lock(m_Lock);
        if (Start > m_Items.size())
            return E_BOUNDS;
        while (*Actual < Capacity && Start + *Actual < m_Items.size())
        {
            rt::Abi<Element>::CopyOut(m_Items[Start + *Actual], &Items[*Actual]);
            ++*Actual;
        }
        return S_OK;
    }

    STDMETHODIMP
    ReplaceAll(
        _In_ UINT32 Count,
        _In_reads_(Count) Element *Items) override
    {
        if (Count && !Items)
            return E_POINTER;
        try
        {
            std::vector<Storage> Replacement(Count);
            for (UINT32 Index = 0; Index < Count; Index++)
                rt::Abi<Element>::Store(Items[Index], Replacement[Index]);
            std::scoped_lock Lock(m_Lock);
            m_Items = std::move(Replacement);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    STDMETHODIMP
    First(
        _COM_Outptr_ wfc::IIterator<T> **Iterator) override
    {
        if (!Iterator)
            return E_POINTER;
        *Iterator = nullptr;
        std::shared_ptr<const std::vector<Storage>> Snapshot;
        if (FAILED(TakeSnapshot(Snapshot)))
            return E_OUTOFMEMORY;
        return rt::MakeAs<wfc::IIterator<T>>(new (std::nothrow) HttpVectorIterator<T>(std::move(Snapshot)), Iterator);
    }

private:
    HRESULT
    TakeSnapshot(
        _Out_ std::shared_ptr<const std::vector<Storage>> &Snapshot)
    {
        try
        {
            std::scoped_lock Lock(m_Lock);
            Snapshot = std::make_shared<const std::vector<Storage>>(m_Items);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    std::mutex m_Lock;
    std::vector<Storage> m_Items;
};

/* Header collections, headers.cpp */

HRESULT
HttpCreateHeaderCollection(
    _In_ HeaderOwner Owner,
    _COM_Outptr_ IInspectable **Collection);

/* Every header as name and value, in the order they were added */
HRESULT
HttpHeaderList(
    _In_ IUnknown *Collection,
    _Out_ std::vector<std::pair<std::wstring, std::wstring>> &Headers);

HRESULT
HttpHeaderText(
    _In_ IUnknown *Collection,
    _In_ PCWSTR Name,
    _Out_ std::wstring &Value,
    _Out_ bool *Present);

HRESULT
HttpHeaderSet(
    _In_ IUnknown *Collection,
    _In_ PCWSTR Name,
    _In_opt_ const std::wstring *Value);

HRESULT
HttpHeaderAppendRaw(
    _In_ IUnknown *Collection,
    _In_ std::wstring_view Name,
    _In_ std::wstring_view Value,
    _Out_ bool *Added);

/* "  name: value\r\n" lines inside braces, as the collections' ToString writes them */
HRESULT
HttpHeaderBlock(
    _In_ IUnknown *Collection,
    _Out_ std::wstring &Text);

bool
HttpIsContentHeader(
    _In_ std::wstring_view Name);

/* Header values, values.cpp */

HRESULT
HttpCreateMediaType(
    _In_ std::wstring_view MediaType,
    _COM_Outptr_ wwhh::IHttpMediaTypeHeaderValue **Value);

bool
HttpParseMediaType(
    _In_ std::wstring_view Text,
    _Out_opt_ wwhh::IHttpMediaTypeHeaderValue **Value);

bool
HttpParseCredentials(
    _In_ std::wstring_view Text,
    _Out_opt_ wwhh::IHttpCredentialsHeaderValue **Value);

HRESULT
HttpCreateMediaTypeFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateCredentialsFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateNameValueFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateContentHeadersFactory(
    _COM_Outptr_ IActivationFactory **Factory);

/* Methods, method.cpp */

HRESULT
HttpCreateMethodFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpStandardMethod(
    _In_ PCWSTR Name,
    _COM_Outptr_ wwh::IHttpMethod **Method);

/* Contents, content.cpp */

HRESULT
HttpCreateStringContentFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateBufferContentFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateStreamContentFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateStreamContent(
    _In_ wss::IInputStream *Stream,
    _COM_Outptr_ wwh::IHttpContent **Content);

/* Reads a content to its end on the calling worker thread and hands back its bytes */
HRESULT
HttpLoadContent(
    _In_ wwh::IHttpContent *Content,
    _In_opt_ std::function<void(UINT64)> Progress,
    _COM_Outptr_ wss::IBuffer **Buffer);

/* Messages, message.cpp */

HRESULT
HttpCreateRequestFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateResponseFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateRequest(
    _In_ wwh::IHttpMethod *Method,
    _In_opt_ wf::IUriRuntimeClass *Uri,
    _COM_Outptr_ wwh::IHttpRequestMessage **Request);

HRESULT
HttpCreateResponse(
    _In_ wwh::HttpStatusCode Status,
    _COM_Outptr_ wwh::IHttpResponseMessage **Response);

/* Originates the error of a response whose status is not a success */
HRESULT
HttpStatusError(
    _In_ wwh::HttpStatusCode Status,
    _In_opt_ HSTRING Reason);

/* Marks a request as sent by a client; a request goes out through a client only once */
HRESULT
HttpClaimRequest(
    _In_ wwh::IHttpRequestMessage *Request);

/* Filters, filter.cpp and transport.cpp */

HRESULT
HttpCreateFilterFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
HttpCreateFilter(
    _COM_Outptr_ wwhf::IHttpFilter **Filter);

/* Settings the transport reads from the filter at send time */
struct HttpFilterSettings
{
    bool AllowAutoRedirect = true;
    bool AutomaticDecompression = true;
    bool UseProxy = true;
    bool NoCookies = false;
    UINT32 MaxConnectionsPerServer = 6;
    std::vector<wscc::ChainValidationResult> IgnorableErrors;
};

/* A WinHTTP session one filter sends all of its requests through */
class HttpTransport;

HRESULT
HttpOpenTransport(
    _In_ bool UseProxy,
    _Out_ std::shared_ptr<HttpTransport> &Session);

void
HttpCloseTransport(
    _In_ HttpTransport &Session);

/* Sends a request on the calling worker thread and builds the response */
void
HttpSendRequest(
    _In_ std::shared_ptr<HttpTransport> Session,
    _In_ HttpFilterSettings Settings,
    _In_ rt::ComPtr<wwh::IHttpRequestMessage> Request,
    _In_ rt::ComPtr<HttpOperation<HttpResponseOperation>> Op);

/* Clients, client.cpp */

HRESULT
HttpCreateClientFactory(
    _COM_Outptr_ IActivationFactory **Factory);
