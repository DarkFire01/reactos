/*
 * PROJECT:     ReactOS Windows Energy Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.Power.PowerManager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "energy.hpp"

#include <atomic>
#include <mutex>

namespace
{
    namespace wsp = ABI::Windows::System::Power;

    /* What Windows reports for a discharge time it does not know, and for running on AC */
    constexpr INT64 DischargeUnknown = 0x7FFFFFFFFFFFFFFF;

    /* Windows is told of battery changes through WNF; here the battery is polled while anyone listens */
    constexpr DWORD PollPeriod = 3000;

    /* Largest remaining capacity the percentage math takes without overflowing */
    constexpr ULONG ChargeMathLimit = 0x147AE14;

    struct PowerState
    {
        wsp::BatteryStatus Battery = wsp::BatteryStatus_NotPresent;
        wsp::EnergySaverStatus Saver = wsp::EnergySaverStatus_Disabled;
        wsp::PowerSupplyStatus Supply = wsp::PowerSupplyStatus_Adequate;
        INT32 Charge = 100;
        INT64 Discharge = DischargeUnknown;
    };

    INT32
    ComputeCharge(
        _In_ ULONG Full,
        _In_ ULONG Remaining)
    {
        if (Full == 0 || Full == MAXULONG || Remaining == MAXULONG)
            return 100;
        if (Remaining > Full || Remaining > ChargeMathLimit)
            return 100;

        /* Rounded to the nearest percent */
        return ((INT32)(200 * Remaining / Full) + 1) / 2;
    }

    INT64
    ComputeDischarge(
        _In_ const SYSTEM_BATTERY_STATE &Battery)
    {
        const ULONG64 Seconds = Battery.EstimatedTime;

        if (!Battery.Discharging || Battery.EstimatedTime == MAXULONG)
            return DischargeUnknown;
        if (Seconds > (ULONG64)DischargeUnknown / 10000000)
            return DischargeUnknown;
        return (INT64)(Seconds * 10000000);
    }

    /* Reads the battery and maps it the way Windows maps the composite battery */
    PowerState
    ReadPowerState(VOID)
    {
        SYSTEM_BATTERY_STATE Battery = {};
        SYSTEM_POWER_STATUS Status = {};
        PowerState State;

        if (!NT_SUCCESS(NtPowerInformation(SystemBatteryState, nullptr, 0, &Battery, sizeof(Battery))))
            return State;

        if (Battery.BatteryPresent)
        {
            if (Battery.Discharging)
                State.Battery = wsp::BatteryStatus_Discharging;
            else if (Battery.Charging)
                State.Battery = wsp::BatteryStatus_Charging;
            else
                State.Battery = wsp::BatteryStatus_Idle;
        }

        if (!Battery.AcOnLine)
            State.Supply = wsp::PowerSupplyStatus_NotPresent;
        else if (Battery.Discharging)
            State.Supply = wsp::PowerSupplyStatus_Inadequate;
        else
            State.Supply = wsp::PowerSupplyStatus_Adequate;

        State.Charge = ComputeCharge(Battery.MaxCapacity, Battery.RemainingCapacity);
        State.Discharge = ComputeDischarge(Battery);

        /* Saver on wins; a machine with a battery has the saver available but off */
        if (GetSystemPowerStatus(&Status) && (Status.SystemStatusFlag & 1))
            State.Saver = wsp::EnergySaverStatus_On;
        else if (Battery.BatteryPresent)
            State.Saver = wsp::EnergySaverStatus_Off;
        return State;
    }

    std::atomic<bool> Polling{ false };

    class PowerManager final : public rt::ActivationFactory<PowerManager, wsp::IPowerManagerStatics, wsp::IPowerManagerStatics2>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.Power.PowerManager"; }

        ~PowerManager()
        {
            if (m_Timer)
            {
                SetThreadpoolTimer(m_Timer, nullptr, 0, 0);
                WaitForThreadpoolTimerCallbacks(m_Timer, TRUE);
                CloseThreadpoolTimer(m_Timer);
            }
        }

        VOID
        Initialize(VOID)
        {
            m_State = ReadPowerState();
        }

        STDMETHODIMP
        get_EnergySaverStatus(
            wsp::EnergySaverStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = Current().Saver;
            return S_OK;
        }

        STDMETHODIMP
        add_EnergySaverStatusChanged(
            EnHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return Subscribe(m_SaverChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_EnergySaverStatusChanged(
            EventRegistrationToken Token) override
        {
            return Unsubscribe(m_SaverChanged, Token);
        }

        STDMETHODIMP
        get_BatteryStatus(
            wsp::BatteryStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = Current().Battery;
            return S_OK;
        }

        STDMETHODIMP
        add_BatteryStatusChanged(
            EnHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return Subscribe(m_BatteryChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_BatteryStatusChanged(
            EventRegistrationToken Token) override
        {
            return Unsubscribe(m_BatteryChanged, Token);
        }

        STDMETHODIMP
        get_PowerSupplyStatus(
            wsp::PowerSupplyStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = Current().Supply;
            return S_OK;
        }

        STDMETHODIMP
        add_PowerSupplyStatusChanged(
            EnHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return Subscribe(m_SupplyChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_PowerSupplyStatusChanged(
            EventRegistrationToken Token) override
        {
            return Unsubscribe(m_SupplyChanged, Token);
        }

        STDMETHODIMP
        get_RemainingChargePercent(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = Current().Charge;
            return S_OK;
        }

        STDMETHODIMP
        add_RemainingChargePercentChanged(
            EnHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return Subscribe(m_ChargeChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_RemainingChargePercentChanged(
            EventRegistrationToken Token) override
        {
            return Unsubscribe(m_ChargeChanged, Token);
        }

        STDMETHODIMP
        get_RemainingDischargeTime(
            wf::TimeSpan *Value) override
        {
            if (!Value)
                return E_POINTER;
            Value->Duration = Current().Discharge;
            return S_OK;
        }

        STDMETHODIMP
        add_RemainingDischargeTimeChanged(
            EnHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return Subscribe(m_DischargeChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_RemainingDischargeTimeChanged(
            EventRegistrationToken Token) override
        {
            return Unsubscribe(m_DischargeChanged, Token);
        }

        /* Without the newer saver levels the status stays Unknown and is reported as unsupported */
        STDMETHODIMP
        get_EnergySaverStatus2(
            wsp::EnergySaverStatus2 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wsp::EnergySaverStatus2_Unknown;
            return S_OK;
        }

        STDMETHODIMP
        get_IsEnergySaverStatus2Supported(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        add_EnergySaverStatus2Changed(
            EnHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Token)
                return E_POINTER;
            return m_Saver2Changed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_EnergySaverStatus2Changed(
            EventRegistrationToken Token) override
        {
            return m_Saver2Changed.Remove(Token);
        }

    private:
        /* While the poll runs it keeps the cache current, otherwise a read refreshes it */
        PowerState
        Current(VOID)
        {
            if (!Polling.load())
            {
                const PowerState Fresh = ReadPowerState();
                std::scoped_lock Lock(m_Lock);
                m_State = Fresh;
                return Fresh;
            }
            std::scoped_lock Lock(m_Lock);
            return m_State;
        }

        HRESULT
        Subscribe(
            _In_ rt::EventSource<EnHandler> &Source,
            _In_opt_ EnHandler *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            if (!Token)
                return E_POINTER;

            const HRESULT Status = Source.Add(Handler, Token);
            if (FAILED(Status))
                return Status;
            StartPolling();
            return S_OK;
        }

        HRESULT
        Unsubscribe(
            _In_ rt::EventSource<EnHandler> &Source,
            _In_ EventRegistrationToken Token)
        {
            const HRESULT Status = Source.Remove(Token);
            if (!Listened())
                StopPolling();
            return Status;
        }

        bool
        Listened(VOID) const
        {
            return !m_SaverChanged.Empty() || !m_BatteryChanged.Empty() || !m_SupplyChanged.Empty() ||
                   !m_ChargeChanged.Empty() || !m_DischargeChanged.Empty();
        }

        VOID
        StartPolling(VOID)
        {
            std::scoped_lock Lock(m_TimerLock);
            if (Polling.load())
                return;
            if (!m_Timer)
            {
                m_Timer = CreateThreadpoolTimer(OnPoll, this, nullptr);
                if (!m_Timer)
                    return;
            }

            /* Catch up with anything that changed since the last read before the poll takes over */
            {
                const PowerState Fresh = ReadPowerState();
                std::scoped_lock StateLock(m_Lock);
                m_State = Fresh;
            }

            ULARGE_INTEGER Due;
            Due.QuadPart = (ULONGLONG)(-(LONGLONG)PollPeriod * 10000);
            FILETIME DueTime;
            DueTime.dwLowDateTime = Due.LowPart;
            DueTime.dwHighDateTime = Due.HighPart;
            Polling.store(true);
            SetThreadpoolTimer(m_Timer, &DueTime, PollPeriod, 0);
        }

        VOID
        StopPolling(VOID)
        {
            std::scoped_lock Lock(m_TimerLock);
            if (!Polling.load())
                return;
            SetThreadpoolTimer(m_Timer, nullptr, 0, 0);
            Polling.store(false);
        }

        static VOID
        CALLBACK
        OnPoll(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_TIMER Timer)
        {
            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Timer);

            static_cast<PowerManager *>(Context)->Poll();
        }

        /* Stores the new state, then raises one event per value that changed, in the order Windows does */
        VOID
        Poll(VOID)
        {
            const PowerState Fresh = ReadPowerState();
            PowerState Old;
            {
                std::scoped_lock Lock(m_Lock);
                Old = m_State;
                m_State = Fresh;
            }

            if (Old.Battery != Fresh.Battery)
                m_BatteryChanged.Invoke(nullptr, nullptr);
            if (Old.Supply != Fresh.Supply)
                m_SupplyChanged.Invoke(nullptr, nullptr);
            if (Old.Charge != Fresh.Charge)
                m_ChargeChanged.Invoke(nullptr, nullptr);
            if (Old.Discharge != Fresh.Discharge)
                m_DischargeChanged.Invoke(nullptr, nullptr);
            if (Old.Saver != Fresh.Saver)
                m_SaverChanged.Invoke(nullptr, nullptr);
        }

        std::mutex m_Lock;
        PowerState m_State;
        std::mutex m_TimerLock;
        PTP_TIMER m_Timer = nullptr;
        rt::EventSource<EnHandler> m_SaverChanged;
        rt::EventSource<EnHandler> m_BatteryChanged;
        rt::EventSource<EnHandler> m_SupplyChanged;
        rt::EventSource<EnHandler> m_ChargeChanged;
        rt::EventSource<EnHandler> m_DischargeChanged;
        rt::EventSource<EnHandler> m_Saver2Changed;
    };
}

bool
EnPowerPolling(VOID) noexcept
{
    return Polling.load();
}

HRESULT
EnCreatePowerManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    PowerManager *Created = new (std::nothrow) PowerManager();

    if (Created)
        Created->Initialize();
    return rt::MakeAs<IActivationFactory>(Created, Factory);
}
