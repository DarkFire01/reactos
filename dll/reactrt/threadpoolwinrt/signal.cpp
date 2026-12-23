/*
 * PROJECT:     ReactOS Thread Pool Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.Threading.Core.SignalNotifier
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "threadpoolwinrt.hpp"

namespace
{
    /* No timeout at all, as AttachToEvent and AttachToSemaphore wait */
    const INT64 WaitForever = -1;

    /*
     * Waits on a named event or semaphore from the normal pool. Each Enable arms one wait and holds a
     * reference for it; the handler runs once per Enable, with TimedOut set when the timeout passed first.
     */
    class SignalNotifier final : public rt::Object<SignalNotifier, wst::Core::ISignalNotifier>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.System.Threading.Core.SignalNotifier"; }

        ~SignalNotifier()
        {
            if (m_Wait)
            {
                SetThreadpoolWait(m_Wait, nullptr, nullptr);
                CloseThreadpoolWait(m_Wait);
            }
            if (m_Settle)
                CloseThreadpoolWork(m_Settle);
            if (m_Object)
                CloseHandle(m_Object);
        }

        HRESULT
        Initialize(
            _In_opt_ wst::Core::ISignalHandler *Handler,
            _In_ INT64 Timeout,
            _In_ HANDLE Object)
        {
            TP_CALLBACK_ENVIRON Environment;

            if (!Handler)
                return E_INVALIDARG;

            HRESULT Status = TpwBindPool(wst::WorkItemPriority_Normal, &Environment);
            if (SUCCEEDED(Status))
                Status = m_Handler.Set(Handler);
            if (FAILED(Status))
                return Status;

            if (!DuplicateHandle(GetCurrentProcess(), Object, GetCurrentProcess(), &m_Object, 0, FALSE, DUPLICATE_SAME_ACCESS))
            {
                m_Object = nullptr;
                m_Handler.Reset();
                return HRESULT_FROM_WIN32(GetLastError());
            }

            /* Kept as a relative due time; a negative timeout ends up positive and means none */
            m_Due = -Timeout;
            m_Wait = CreateThreadpoolWait(Signaled, this, &Environment);
            if (m_Wait)
                m_Settle = CreateThreadpoolWork(Settle, this, &Environment);
            if (!m_Wait || !m_Settle)
            {
                m_Handler.Reset();
                return HRESULT_FROM_WIN32(GetLastError());
            }
            return S_OK;
        }

        /* ISignalNotifier */
        STDMETHODIMP
        Enable() override
        {
            if (m_Enabled.exchange(true) || m_Terminated.load())
                return E_ILLEGAL_METHOD_CALL;

            AddRef();
            m_Armed.store(true);

            FILETIME Due;
            Due.dwLowDateTime = static_cast<DWORD>(m_Due);
            Due.dwHighDateTime = static_cast<DWORD>(static_cast<UINT64>(m_Due) >> 32);
            SetThreadpoolWait(m_Wait, m_Object, m_Due > 0 ? nullptr : &Due);
            return S_OK;
        }

        /* Stops for good; an armed wait that never fired gives its reference back */
        STDMETHODIMP
        Terminate() override
        {
            m_Terminated.store(true);
            SetThreadpoolWait(m_Wait, nullptr, nullptr);
            if (m_Armed.load())
            {
                AddRef();
                SubmitThreadpoolWork(m_Settle);
            }
            return S_OK;
        }

    private:
        static VOID
        CALLBACK
        Signaled(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WAIT Wait,
            _In_ TP_WAIT_RESULT Result)
        {
            SignalNotifier *Self = static_cast<SignalNotifier *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Wait);

            const bool Owned = Self->m_Armed.exchange(false);
            if (!Self->m_Terminated.load())
            {
                rt::ComPtr<wst::Core::ISignalHandler> Handler;

                Self->m_Enabled.store(false);
                if (SUCCEEDED(Self->m_Handler.Get(Handler.Put())) && Handler)
                    Handler->Invoke(Self, Result == WAIT_TIMEOUT);
            }
            if (Owned)
                Self->Release();
        }

        /* After Terminate, waits out a wait callback already on its way, then takes back what it left */
        static VOID
        CALLBACK
        Settle(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WORK Work)
        {
            SignalNotifier *Self = static_cast<SignalNotifier *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Work);

            WaitForThreadpoolWaitCallbacks(Self->m_Wait, FALSE);
            if (Self->m_Armed.exchange(false))
                Self->Release();
            Self->Release();
        }

        TpwDelegate<wst::Core::ISignalHandler> m_Handler;
        HANDLE m_Object = nullptr;
        INT64 m_Due = 0;
        PTP_WAIT m_Wait = nullptr;
        PTP_WORK m_Settle = nullptr;
        std::atomic<bool> m_Enabled{ false };
        std::atomic<bool> m_Armed{ false };
        std::atomic<bool> m_Terminated{ false };
    };

    typedef HANDLE (WINAPI *OPEN_NAMED_OBJECT)(DWORD Access, BOOL Inherit, LPCWSTR Name);

    /* Opens the named object for waiting and hands it to a new notifier */
    HRESULT
    AttachToNamed(
        _In_ OPEN_NAMED_OBJECT Open,
        _In_opt_ HSTRING Name,
        _In_opt_ wst::Core::ISignalHandler *Handler,
        _In_ INT64 Timeout,
        _Outptr_ wst::Core::ISignalNotifier **Notifier)
    {
        if (!Notifier)
            return E_POINTER;
        *Notifier = nullptr;

        HANDLE Object = Open(SYNCHRONIZE, FALSE, WindowsGetStringRawBuffer(Name, nullptr));
        if (!Object)
            return HRESULT_FROM_WIN32(GetLastError());

        HRESULT Status = E_OUTOFMEMORY;
        rt::ComPtr<SignalNotifier> Created = rt::Make<SignalNotifier>();
        if (Created)
            Status = Created->Initialize(Handler, Timeout, Object);
        CloseHandle(Object);
        if (FAILED(Status))
            return Status;
        *Notifier = Created.Detach();
        return S_OK;
    }

    class SignalNotifierFactory final : public rt::ActivationFactory<SignalNotifierFactory, wst::Core::ISignalNotifierStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.Threading.Core.SignalNotifier"; }

        STDMETHODIMP
        AttachToEvent(
            HSTRING Name,
            wst::Core::ISignalHandler *Handler,
            wst::Core::ISignalNotifier **Notifier) override
        {
            return AttachToNamed(OpenEventW, Name, Handler, WaitForever, Notifier);
        }

        STDMETHODIMP
        AttachToEventWithTimeout(
            HSTRING Name,
            wst::Core::ISignalHandler *Handler,
            wf::TimeSpan Timeout,
            wst::Core::ISignalNotifier **Notifier) override
        {
            if (Timeout.Duration < 0)
                return E_INVALIDARG;
            return AttachToNamed(OpenEventW, Name, Handler, Timeout.Duration, Notifier);
        }

        STDMETHODIMP
        AttachToSemaphore(
            HSTRING Name,
            wst::Core::ISignalHandler *Handler,
            wst::Core::ISignalNotifier **Notifier) override
        {
            return AttachToNamed(OpenSemaphoreW, Name, Handler, WaitForever, Notifier);
        }

        STDMETHODIMP
        AttachToSemaphoreWithTimeout(
            HSTRING Name,
            wst::Core::ISignalHandler *Handler,
            wf::TimeSpan Timeout,
            wst::Core::ISignalNotifier **Notifier) override
        {
            if (Timeout.Duration < 0)
                return E_INVALIDARG;
            return AttachToNamed(OpenSemaphoreW, Name, Handler, Timeout.Duration, Notifier);
        }
    };
}

HRESULT
TpwCreateSignalNotifierFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SignalNotifierFactory>(Factory);
}
