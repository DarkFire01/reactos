/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Suspending, Resuming, EnteredBackground and LeavingBackground
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

namespace
{
    /* Counts the deferrals of one event and signals Done once the handlers and every deferral finished */
    class DeferralGate
    {
    public:
        explicit DeferralGate(
            std::function<void()> Finished = nullptr) noexcept : m_Done(CreateEventW(nullptr, TRUE, FALSE, nullptr)), m_Finished(std::move(Finished))
        {
        }

        ~DeferralGate()
        {
            if (m_Done)
                CloseHandle(m_Done);
        }

        void Take() noexcept { m_Pending.fetch_add(1); }

        void
        Give() noexcept
        {
            if (m_Pending.fetch_sub(1) != 1)
                return;
            if (m_Done)
                SetEvent(m_Done);
            if (m_Finished)
                m_Finished();
        }

        HANDLE Done() const noexcept { return m_Done; }

    private:
        /* The raising code holds one until the handlers returned */
        std::atomic<LONG> m_Pending{ 1 };
        HANDLE m_Done;
        std::function<void()> m_Finished;
    };

    HRESULT
    GateDeferral(
        _In_ const std::shared_ptr<DeferralGate> &Gate,
        _Outptr_ wf::IDeferral **Deferral) noexcept
    {
        Gate->Take();
        const HRESULT Status = AcCreateDeferral([Gate]() { Gate->Give(); }, Deferral);
        if (FAILED(Status))
            Gate->Give();
        return Status;
    }

    class LeavingBackgroundEventArgs final : public rt::Object<LeavingBackgroundEventArgs, wam::ILeavingBackgroundEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.LeavingBackgroundEventArgs"; }

        explicit LeavingBackgroundEventArgs(
            std::shared_ptr<DeferralGate> Gate) noexcept : m_Gate(std::move(Gate))
        {
        }

        STDMETHODIMP
        GetDeferral(
            wf::IDeferral **Deferral) override
        {
            if (!Deferral)
                return E_POINTER;
            return GateDeferral(m_Gate, Deferral);
        }

    private:
        std::shared_ptr<DeferralGate> m_Gate;
    };

    class EnteredBackgroundEventArgs final : public rt::Object<EnteredBackgroundEventArgs, wam::IEnteredBackgroundEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.EnteredBackgroundEventArgs"; }

        explicit EnteredBackgroundEventArgs(
            std::shared_ptr<DeferralGate> Gate) noexcept : m_Gate(std::move(Gate))
        {
        }

        STDMETHODIMP
        GetDeferral(
            wf::IDeferral **Deferral) override
        {
            if (!Deferral)
                return E_POINTER;
            return GateDeferral(m_Gate, Deferral);
        }

    private:
        std::shared_ptr<DeferralGate> m_Gate;
    };

    class SuspendingDeferral final : public rt::Object<SuspendingDeferral, wam::ISuspendingDeferral>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.SuspendingDeferral"; }

        explicit SuspendingDeferral(
            std::shared_ptr<DeferralGate> Gate) noexcept : m_Gate(std::move(Gate))
        {
            m_Gate->Take();
        }

        ~SuspendingDeferral()
        {
            Complete();
        }

        STDMETHODIMP
        Complete() override
        {
            if (!m_Completed.exchange(true))
                m_Gate->Give();
            return S_OK;
        }

    private:
        std::shared_ptr<DeferralGate> m_Gate;
        std::atomic<bool> m_Completed{ false };
    };

    class SuspendingOperation final : public rt::Object<SuspendingOperation, wam::ISuspendingOperation>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.SuspendingOperation"; }

        SuspendingOperation(
            std::shared_ptr<DeferralGate> Gate,
            wf::DateTime Deadline) noexcept : m_Gate(std::move(Gate)), m_Deadline(Deadline)
        {
        }

        STDMETHODIMP
        GetDeferral(
            wam::ISuspendingDeferral **Deferral) override
        {
            return rt::MakeAs<wam::ISuspendingDeferral>(new (std::nothrow) SuspendingDeferral(m_Gate), Deferral);
        }

        STDMETHODIMP
        get_Deadline(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Deadline;
            return S_OK;
        }

    private:
        std::shared_ptr<DeferralGate> m_Gate;
        wf::DateTime m_Deadline;
    };

    class SuspendingEventArgs final : public rt::Object<SuspendingEventArgs, wam::ISuspendingEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.SuspendingEventArgs"; }

        explicit SuspendingEventArgs(
            wam::ISuspendingOperation *Operation) noexcept : m_Operation(Operation)
        {
        }

        STDMETHODIMP
        get_SuspendingOperation(
            wam::ISuspendingOperation **Value) override
        {
            return m_Operation.CopyTo(Value);
        }

    private:
        rt::ComPtr<wam::ISuspendingOperation> m_Operation;
    };

    std::mutex VisibilityLock;
    LONG VisibleViews;

    /* Raises Event with Args made over a gate, on the calling thread */
    template <class Args, class Source>
    void
    RaiseBackgroundEvent(
        _In_ Source &Event,
        _In_ std::function<void()> Finished)
    {
        std::shared_ptr<DeferralGate> Gate;
        try
        {
            Gate = std::make_shared<DeferralGate>(Finished);
        }
        catch (...)
        {
            if (Finished)
                Finished();
            return;
        }
        rt::ComPtr<Args> Created = rt::Make<Args>(Gate);
        if (!Created)
        {
            Gate->Give();
            return;
        }
        Event.Invoke(static_cast<IInspectable *>(nullptr), Created.Get());
        Gate->Give();
    }
}

void
AcViewVisibilityChanged(
    _In_ bool Visible,
    _In_opt_ std::function<void()> Finished) noexcept
{
    bool Raise;

    {
        std::scoped_lock Lock(VisibilityLock);
        if (Visible)
            Raise = ++VisibleViews == 1;
        else
            Raise = VisibleViews > 0 && --VisibleViews == 0;
    }
    if (!Raise)
    {
        if (Finished)
            Finished();
        return;
    }
    if (Visible)
        RaiseBackgroundEvent<LeavingBackgroundEventArgs>(AcAppEvents().LeavingBackground, std::move(Finished));
    else
        RaiseBackgroundEvent<EnteredBackgroundEventArgs>(AcAppEvents().EnteredBackground, std::move(Finished));
}

void
AcSuspend(
    _In_ wf::DateTime Deadline) noexcept
{
    std::shared_ptr<DeferralGate> Gate;
    FILETIME Now;

    try
    {
        Gate = std::make_shared<DeferralGate>();
    }
    catch (...)
    {
        return;
    }
    rt::ComPtr<SuspendingOperation> Operation = rt::Make<SuspendingOperation>(Gate, Deadline);
    if (!Operation)
        return;
    rt::ComPtr<SuspendingEventArgs> Args = rt::Make<SuspendingEventArgs>(Operation.Get());
    if (!Args)
        return;

    AcAppEvents().Suspending.Invoke(static_cast<IInspectable *>(nullptr), Args.Get());
    Gate->Give();

    /* DateTime and FILETIME count the same 100 ns units from the same epoch */
    GetSystemTimeAsFileTime(&Now);
    const INT64 Current = static_cast<INT64>((static_cast<ULONGLONG>(Now.dwHighDateTime) << 32) | Now.dwLowDateTime);
    const INT64 Left = Deadline.UniversalTime - Current;
    if (Left > 0 && Gate->Done())
        WaitForSingleObject(Gate->Done(), static_cast<DWORD>(std::min<INT64>(Left / 10000, MAXDWORD - 1)));
}

void
AcResume() noexcept
{
    AcAppEvents().Resuming.Invoke(static_cast<IInspectable *>(nullptr), static_cast<IInspectable *>(nullptr));
}
