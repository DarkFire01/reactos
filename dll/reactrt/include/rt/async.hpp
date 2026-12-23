/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IAsyncOperation and IAsyncOperationWithProgress objects completed by their producer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <objbase.h>
#include <roapi.h>
#include <windows.foundation.h>
#include <rt/comptr.hpp>
#include <rt/foundation.hpp>
#include <rt/object.hpp>

namespace rt
{
    namespace wf = ABI::Windows::Foundation;

    /* An agile completion delegate that runs a callable once; Invoke takes the delegate interface's own arguments */
    template <class Interface, class Function, class Member = decltype(&Interface::Invoke)>
    class Delegate;

    template <class Interface, class Function, class Owner, class... Args>
    class Delegate<Interface, Function, HRESULT (STDMETHODCALLTYPE Owner::*)(Args...)> final : public Interface
    {
    public:
        explicit Delegate(
            Function Callable) : m_Callable(std::move(Callable))
        {
            ObjectCount.fetch_add(1);
        }

        ~Delegate()
        {
            ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Interface)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<Interface *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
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

        /* Runs once, then lets go of what the callable captured */
        STDMETHODIMP
        Invoke(
            Args... Arguments) override
        {
            std::optional<Function> Callable;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Callable)
                    Callable.emplace(std::move(*m_Callable));
                m_Callable.reset();
            }
            return Callable ? (*Callable)(Arguments...) : S_OK;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        std::mutex m_Lock;
        std::optional<Function> m_Callable;
    };

    template <class Interface, class Function>
    ComPtr<Interface>
    MakeDelegate(
        Function &&Callable) noexcept
    {
        try
        {
            return Adopt<Interface>(new (std::nothrow) Delegate<Interface, std::decay_t<Function>>(std::forward<Function>(Callable)));
        }
        catch (...)
        {
            return nullptr;
        }
    }

    template <class Interface>
    struct AsyncTraits;

    template <class T>
    struct AsyncTraits<wf::IAsyncOperation<T>>
    {
        using Handler = wf::IAsyncOperationCompletedHandler<T>;
        using Result = typename wf::Internal::GetAbiType<typename wf::IAsyncOperation<T>::TResult_complex>::type;
    };

    template <class T, class P>
    struct AsyncTraits<wf::IAsyncOperationWithProgress<T, P>>
    {
        using Handler = wf::IAsyncOperationWithProgressCompletedHandler<T, P>;
        using Progress = wf::IAsyncOperationProgressHandler<T, P>;
        using Result = typename wf::Internal::GetAbiType<typename wf::IAsyncOperationWithProgress<T, P>::TResult_complex>::type;
    };

    /* The operation interface plus its progress slots; producers that have progress call ReportProgress */
    template <class Interface>
    struct AsyncInterface : Interface
    {
        using RtInterface = Interface;
    };

    template <class T, class P>
    struct AsyncInterface<wf::IAsyncOperationWithProgress<T, P>> : wf::IAsyncOperationWithProgress<T, P>
    {
        using RtInterface = wf::IAsyncOperationWithProgress<T, P>;
        using Progress = typename AsyncTraits<RtInterface>::Progress;
        using ProgressValue = typename wf::Internal::GetAbiType<typename Progress::TProgress_complex>::type;

        STDMETHODIMP
        put_Progress(
            Progress *Handler) override
        {
            std::scoped_lock Lock(m_ProgressLock);
            m_Progress = Handler;
            return S_OK;
        }

        STDMETHODIMP
        get_Progress(
            Progress **Handler) override
        {
            std::scoped_lock Lock(m_ProgressLock);
            return m_Progress.CopyTo(Handler);
        }

        /* Calls the progress handler, if one is set, on the producer's thread */
        void
        ReportProgress(
            ProgressValue Value)
        {
            ComPtr<Progress> Handler;
            {
                std::scoped_lock Lock(m_ProgressLock);
                Handler = m_Progress;
            }
            if (Handler)
                Handler->Invoke(this, Value);
        }

    private:
        std::mutex m_ProgressLock;
        ComPtr<Progress> m_Progress;
    };

    /*
     * An asynchronous operation whose producer calls Complete, Fail or ReportCanceled. Cancel and Close
     * are passed on to the producer's own inner operation when it set one. As in Windows, the completed
     * handler may be assigned once, fires at most once (right away when assigned after completion), the
     * id is always 1, and an operation can only be closed once it is no longer running.
     */
    template <class Interface>
    class AsyncOperation final : public Object<AsyncOperation<Interface>, wf::IAsyncInfo, AsyncInterface<Interface>>
    {
        using Handler = typename AsyncTraits<Interface>::Handler;
        using Result = typename AsyncTraits<Interface>::Result;
        using Base = Object<AsyncOperation<Interface>, wf::IAsyncInfo, AsyncInterface<Interface>>;

        enum class State
        {
            Started = wf::AsyncStatus_Started,
            Completed = wf::AsyncStatus_Completed,
            Canceled = wf::AsyncStatus_Canceled,
            Error = wf::AsyncStatus_Error,
            Closed = 4
        };

    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return InterfaceName<Interface>::Value; }

        ~AsyncOperation()
        {
            ReleaseResult(m_Result);
        }

        /* The operation Cancel and Close are forwarded to */
        void
        SetInner(
            IUnknown *Inner)
        {
            std::scoped_lock Lock(m_Lock);
            m_Inner = Inner;
        }

        void
        Complete(
            Result Value)
        {
            {
                std::scoped_lock Lock(m_Lock);
                KeepResult(Value);
                ReleaseResult(m_Result);
                m_Result = Value;
                if (m_State == State::Started || m_State == State::Canceled)
                    m_State = State::Completed;
                m_Inner.Reset();
            }
            Fire();
        }

        /* Only the first failure counts */
        void
        Fail(
            HRESULT Error)
        {
            {
                std::scoped_lock Lock(m_Lock);
                m_Inner.Reset();
                if (m_Error != S_OK)
                    return;
                m_Error = Error;
                if (m_State != State::Started && m_State != State::Canceled)
                    return;
                m_State = State::Error;
            }
            Fire();
        }

        /* The producer saw its work canceled; an operation nobody canceled ends as completed with no result */
        void
        ReportCanceled()
        {
            {
                std::scoped_lock Lock(m_Lock);
                if (m_State == State::Started)
                    m_State = State::Completed;
                m_Inner.Reset();
            }
            Fire();
        }

        STDMETHODIMP
        put_Completed(
            Handler *Callback) override
        {
            ComPtr<IAgileReference> Reference;
            bool Done;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_State == State::Closed)
                    return E_ILLEGAL_METHOD_CALL;
                if (m_Assigned)
                    return E_ILLEGAL_DELEGATE_ASSIGNMENT;
                m_Assigned = true;
                if (!Callback)
                    return S_OK;
                const HRESULT Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(Handler), Callback, Reference.Put());
                if (FAILED(Status))
                    return Status;
                m_Handler = Reference;
                Done = m_State != State::Started;
            }
            if (Done)
                Fire();
            return S_OK;
        }

        /* The handler, only while it has not fired yet */
        STDMETHODIMP
        get_Completed(
            Handler **Callback) override
        {
            if (!Callback)
                return E_POINTER;
            *Callback = nullptr;
            ComPtr<IAgileReference> Reference;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_State == State::Closed)
                    return E_ILLEGAL_METHOD_CALL;
                Reference = m_Handler;
            }
            if (!Reference)
                return S_OK;
            return Reference->Resolve(__uuidof(Handler), reinterpret_cast<void **>(Callback));
        }

        STDMETHODIMP
        GetResults(
            Result *Out) override
        {
            if (!Out)
                return E_POINTER;
            *Out = Result();
            std::scoped_lock Lock(m_Lock);
            if (m_State == State::Error)
                return m_Error;
            if (m_State != State::Completed)
                return E_ILLEGAL_METHOD_CALL;
            KeepResult(m_Result);
            *Out = m_Result;
            return S_OK;
        }

        STDMETHODIMP
        get_Id(
            UINT32 *Id) override
        {
            if (!Id)
                return E_POINTER;
            *Id = 1;
            return Usable();
        }

        STDMETHODIMP
        get_Status(
            wf::AsyncStatus *Status) override
        {
            if (!Status)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Status = static_cast<wf::AsyncStatus>(m_State);
            return m_State == State::Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
        }

        STDMETHODIMP
        get_ErrorCode(
            HRESULT *Error) override
        {
            if (!Error)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_State == State::Closed)
            {
                *Error = E_ILLEGAL_METHOD_CALL;
                return E_ILLEGAL_METHOD_CALL;
            }
            *Error = m_State == State::Error ? m_Error : S_OK;
            return S_OK;
        }

        /* Only a running operation is canceled; the handler fires when the producer reports back */
        STDMETHODIMP
        Cancel() override
        {
            ComPtr<IUnknown> Inner;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_State != State::Started)
                    return S_OK;
                m_State = State::Canceled;
                Inner = m_Inner;
            }
            if (auto Info = Inner.template TryAs<wf::IAsyncInfo>())
                Info->Cancel();
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            ComPtr<IUnknown> Inner;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_State == State::Started)
                    return E_ILLEGAL_STATE_CHANGE;
                m_State = State::Closed;
                Inner = std::move(m_Inner);
            }
            if (auto Info = Inner.template TryAs<wf::IAsyncInfo>())
                Info->Close();
            return S_OK;
        }

    private:
        static void
        KeepResult(
            Result Value) noexcept
        {
            if constexpr (std::is_pointer_v<Result>)
            {
                if (Value)
                    Value->AddRef();
            }
        }

        static void
        ReleaseResult(
            Result Value) noexcept
        {
            if constexpr (std::is_pointer_v<Result>)
            {
                if (Value)
                    Value->Release();
            }
        }

        HRESULT
        Usable()
        {
            std::scoped_lock Lock(m_Lock);
            return m_State == State::Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
        }

        /* Calls the handler once, with whatever state the operation is in by then */
        void
        Fire()
        {
            ComPtr<IAgileReference> Reference;
            wf::AsyncStatus Status;
            {
                std::scoped_lock Lock(m_Lock);
                if (!m_Handler || m_Fired)
                    return;
                m_Fired = true;
                Reference = std::move(m_Handler);
                m_Handler.Reset();
                Status = static_cast<wf::AsyncStatus>(m_State);
            }

            ComPtr<Handler> Callback;
            if (FAILED(Reference->Resolve(__uuidof(Handler), Callback.PutVoid())) || !Callback)
                return;
            ComPtr<AsyncOperation> Self(this);

            /* A handler in another process on this machine gets the operation marshaled table strong for the call */
            ComPtr<IStream> Pinned;
            if (auto Options = Callback.template TryAs<IRpcOptions>())
            {
                ULONG_PTR Locality = 0;
                if (SUCCEEDED(Options->Query(Callback.Get(), COMBND_SERVER_LOCALITY, &Locality)) && Locality == SERVER_LOCALITY_MACHINE_LOCAL &&
                    SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, Pinned.Put())) &&
                    FAILED(CoMarshalInterface(Pinned.Get(), __uuidof(Interface), static_cast<Interface *>(this), MSHCTX_LOCAL, nullptr, MSHLFLAGS_TABLESTRONG)))
                {
                    Pinned.Reset();
                }
            }

            Callback->Invoke(static_cast<Interface *>(this), Status);
            if (Pinned)
            {
                const LARGE_INTEGER Start = {};
                Pinned->Seek(Start, STREAM_SEEK_SET, nullptr);
                CoReleaseMarshalData(Pinned.Get());
            }
        }

        std::mutex m_Lock;
        State m_State = State::Started;
        HRESULT m_Error = S_OK;
        Result m_Result = Result();
        ComPtr<IAgileReference> m_Handler;
        ComPtr<IUnknown> m_Inner;
        bool m_Assigned = false;
        bool m_Fired = false;
    };
}
