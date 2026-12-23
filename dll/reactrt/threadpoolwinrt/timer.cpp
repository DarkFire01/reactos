/*
 * PROJECT:     ReactOS Thread Pool Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.Threading.ThreadPoolTimer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "threadpoolwinrt.hpp"

namespace
{
    /* Longest coalescing window the pool may add to a due time, in milliseconds */
    const ULONG LongestWindow = 300;

    /*
     * A one shot or periodic timer on the normal pool. It keeps itself alive until Cancel, which a one
     * shot timer calls on itself after firing. Once every elapsed call is over, the elapsed handler is let
     * go and the destroyed handler runs on a pool thread.
     */
    class ThreadPoolTimer final : public rt::Object<ThreadPoolTimer, wst::IThreadPoolTimer>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.System.Threading.ThreadPoolTimer"; }

        ~ThreadPoolTimer()
        {
            if (m_Timer)
            {
                SetThreadpoolTimer(m_Timer, nullptr, 0, 0);
                WaitForThreadpoolTimerCallbacks(m_Timer, TRUE);
                CloseThreadpoolTimer(m_Timer);
            }
            if (m_Teardown)
                CloseThreadpoolWork(m_Teardown);
        }

        HRESULT
        Initialize(
            _In_opt_ wst::ITimerElapsedHandler *Handler,
            _In_ INT64 Delay,
            _In_ INT64 Period,
            _In_opt_ wst::ITimerDestroyedHandler *Destroyed)
        {
            TP_CALLBACK_ENVIRON Environment;

            m_Delay = Delay;
            m_Period = Period;
            if (!Handler)
                return E_INVALIDARG;

            HRESULT Status = TpwBindPool(wst::WorkItemPriority_Normal, &Environment);
            if (SUCCEEDED(Status))
                Status = m_Elapsed.Set(Handler);
            if (SUCCEEDED(Status) && Destroyed)
                Status = m_Destroyed.Set(Destroyed);
            if (FAILED(Status))
                return Fail(Status);

            m_Timer = CreateThreadpoolTimer(Elapsed, this, &Environment);
            if (m_Timer)
                m_Teardown = CreateThreadpoolWork(Teardown, this, &Environment);
            if (!m_Timer || !m_Teardown)
                return Fail(HRESULT_FROM_WIN32(GetLastError()));

            /* The armed timer owns a reference until its teardown has run */
            AddRef();

            LARGE_INTEGER Due;
            Due.QuadPart = -Delay;
            FILETIME DueTime = { Due.LowPart, static_cast<DWORD>(Due.HighPart) };
            ULONG Window = static_cast<ULONG>(static_cast<LONG>(Delay) / 10000) >> 4;
            if (Window > LongestWindow)
                Window = LongestWindow;
            SetThreadpoolTimer(m_Timer, &DueTime, static_cast<DWORD>(Period / 10000), Window);
            return S_OK;
        }

        /* IThreadPoolTimer */
        STDMETHODIMP
        get_Period(
            wf::TimeSpan *Value) override
        {
            if (!Value)
                return E_POINTER;
            Value->Duration = m_Period.load();
            return S_OK;
        }

        STDMETHODIMP
        get_Delay(
            wf::TimeSpan *Value) override
        {
            if (!Value)
                return E_POINTER;
            Value->Duration = m_Delay.load();
            return S_OK;
        }

        /* Stops the timer for good; only the first call does anything */
        STDMETHODIMP
        Cancel() override
        {
            if (m_Canceled.exchange(true))
                return S_OK;

            SetThreadpoolTimer(m_Timer, nullptr, 0, 0);
            m_Delay.store(0);
            m_Period.store(0);

            /* May be running inside an elapsed call, so the wait for them happens on another thread */
            SubmitThreadpoolWork(m_Teardown);
            return S_OK;
        }

    private:
        HRESULT
        Fail(
            _In_ HRESULT Status)
        {
            m_Elapsed.Reset();
            m_Destroyed.Reset();
            return Status;
        }

        static VOID
        CALLBACK
        Elapsed(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_TIMER Timer)
        {
            ThreadPoolTimer *Self = static_cast<ThreadPoolTimer *>(Context);
            rt::ComPtr<wst::ITimerElapsedHandler> Handler;

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Timer);

            if (Self->m_Canceled.load())
                return;

            if (SUCCEEDED(Self->m_Elapsed.Get(Handler.Put())) && Handler)
                Handler->Invoke(Self);
            Handler.Reset();

            if (Self->m_Period.load() == 0)
                Self->Cancel();
        }

        /* Waits out the elapsed calls, then lets the handlers and the armed reference go */
        static VOID
        CALLBACK
        Teardown(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WORK Work)
        {
            ThreadPoolTimer *Self = static_cast<ThreadPoolTimer *>(Context);
            TpwDelegate<wst::ITimerDestroyedHandler> Destroyed;
            rt::ComPtr<wst::ITimerDestroyedHandler> Handler;

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Work);

            WaitForThreadpoolTimerCallbacks(Self->m_Timer, FALSE);
            CloseThreadpoolTimer(Self->m_Timer);
            Self->m_Timer = nullptr;

            Self->m_Elapsed.Reset();
            Self->m_Destroyed.MoveTo(Destroyed);
            if (SUCCEEDED(Destroyed.Get(Handler.Put())) && Handler)
                Handler->Invoke(Self);
            Handler.Reset();
            Destroyed.Reset();

            Self->Release();
        }

        std::atomic<INT64> m_Delay{ 0 };
        std::atomic<INT64> m_Period{ 0 };
        std::atomic<bool> m_Canceled{ false };
        TpwDelegate<wst::ITimerElapsedHandler> m_Elapsed;
        TpwDelegate<wst::ITimerDestroyedHandler> m_Destroyed;
        PTP_TIMER m_Timer = nullptr;
        PTP_WORK m_Teardown = nullptr;
    };

    class TimerFactory final : public rt::ActivationFactory<TimerFactory, wst::IThreadPoolTimerStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.Threading.ThreadPoolTimer"; }

        STDMETHODIMP
        CreatePeriodicTimer(
            wst::ITimerElapsedHandler *Handler,
            wf::TimeSpan Period,
            wst::IThreadPoolTimer **Timer) override
        {
            return CreatePeriodicTimerWithCompletion(Handler, Period, nullptr, Timer);
        }

        STDMETHODIMP
        CreateTimer(
            wst::ITimerElapsedHandler *Handler,
            wf::TimeSpan Delay,
            wst::IThreadPoolTimer **Timer) override
        {
            return CreateTimerWithCompletion(Handler, Delay, nullptr, Timer);
        }

        /* The first tick comes one period after creation */
        STDMETHODIMP
        CreatePeriodicTimerWithCompletion(
            wst::ITimerElapsedHandler *Handler,
            wf::TimeSpan Period,
            wst::ITimerDestroyedHandler *Destroyed,
            wst::IThreadPoolTimer **Timer) override
        {
            return Make(Handler, Period.Duration, Period.Duration, Destroyed, Timer);
        }

        STDMETHODIMP
        CreateTimerWithCompletion(
            wst::ITimerElapsedHandler *Handler,
            wf::TimeSpan Delay,
            wst::ITimerDestroyedHandler *Destroyed,
            wst::IThreadPoolTimer **Timer) override
        {
            return Make(Handler, Delay.Duration, 0, Destroyed, Timer);
        }

    private:
        static HRESULT
        Make(
            _In_opt_ wst::ITimerElapsedHandler *Handler,
            _In_ INT64 Delay,
            _In_ INT64 Period,
            _In_opt_ wst::ITimerDestroyedHandler *Destroyed,
            _Outptr_ wst::IThreadPoolTimer **Timer)
        {
            if (!Timer)
                return E_POINTER;
            *Timer = nullptr;

            rt::ComPtr<ThreadPoolTimer> Created = rt::Make<ThreadPoolTimer>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->Initialize(Handler, Delay, Period, Destroyed);
            if (FAILED(Status))
                return Status;
            *Timer = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
TpwCreateTimerFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<TimerFactory>(Factory);
}
