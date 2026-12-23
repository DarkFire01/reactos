/*
 * PROJECT:     ReactOS Resource Manager Client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows.System.MemoryManager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "rmclient.hpp"

namespace
{
    /* Process information class that reports the commit of the job around a process */
    constexpr ULONG RmJobCommitClass = 69;

    /* What that class returns, in bytes */
    struct RmJobCommit
    {
        ULONGLONG SharedCommit;
        ULONGLONG PrivateCommit;
        ULONGLONG PeakPrivateCommit;
        ULONGLONG PrivateCommitLimit;
        ULONGLONG TotalCommitLimit;
    };

    /* SystemBasicPerformanceInformation, counted in pages */
    struct RmCommitPages
    {
        SIZE_T AvailablePages;
        SIZE_T CommittedPages;
        SIZE_T CommitLimit;
        SIZE_T PeakCommitment;
    };

    /* VM_COUNTERS_EX followed by the working set totals newer kernels append */
    struct RmVmCounters
    {
        VM_COUNTERS_EX Counters;
        SIZE_T PrivateWorkingSetSize;
        SIZE_T SharedCommitUsage;
    };

    HRESULT
    RmNtResult(
        _In_ NTSTATUS Status) noexcept
    {
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
    }

    /*
     * Limits, levels and their events come from the resource manager service over local RPC. ReactOS
     * has no such service, so the bind fails as an unregistered endpoint, in the client's encoding.
     */
    HRESULT
    RmConnect(VOID) noexcept
    {
        return static_cast<HRESULT>(0xD0070000 | EPT_S_NOT_REGISTERED);
    }

    /*
     * Reads the job commit and the app limits. With no resource manager the job limit is both the
     * limit and the expected limit; an unset limit becomes the system commit limit.
     */
    HRESULT
    RmQueryCommit(
        _Out_ RmJobCommit *Job,
        _Out_ PULONGLONG Limit,
        _Out_ PULONGLONG Expected) noexcept
    {
        SYSTEM_BASIC_INFORMATION Basic;
        RmCommitPages Pages;
        ULONG Returned = 0;
        NTSTATUS Status;

        ZeroMemory(Job, sizeof(*Job));
        *Limit = 0;
        *Expected = 0;

        Status = NtQueryInformationProcess(NtCurrentProcess(),
                                           static_cast<PROCESSINFOCLASS>(RmJobCommitClass),
                                           Job,
                                           sizeof(*Job),
                                           nullptr);
        if (!NT_SUCCESS(Status))
        {
            ZeroMemory(Job, sizeof(*Job));
            return RmNtResult(Status);
        }

        *Limit = Job->TotalCommitLimit;
        *Expected = Job->TotalCommitLimit;
        if (*Limit != 0 && *Limit != MAXULONGLONG)
            return S_OK;

        ZeroMemory(&Basic, sizeof(Basic));
        ZeroMemory(&Pages, sizeof(Pages));
        NtQuerySystemInformation(SystemBasicInformation, &Basic, sizeof(Basic), nullptr);
        Status = NtQuerySystemInformation(SystemBasicPerformanceInformation, &Pages, sizeof(Pages), &Returned);
        if (!NT_SUCCESS(Status))
        {
            ZeroMemory(Job, sizeof(*Job));
            *Limit = 0;
            *Expected = 0;
            return RmNtResult(Status);
        }
        *Limit = static_cast<ULONGLONG>(Basic.PageSize) * Pages.CommitLimit;
        return S_OK;
    }

    /* Snapshot of the app commit; bound to the apartment that made it */
    class AppMemoryReport final : public rt::Object<AppMemoryReport, ws::IAppMemoryReport, ws::IAppMemoryReport2>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.AppMemoryReport"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(ws::IAppMemoryReport), __uuidof(IWeakReferenceSource),
                                        __uuidof(ws::IAppMemoryReport2), __uuidof(IInspectable) };
            return List;
        }

        AppMemoryReport(
            _In_ ULONGLONG PrivateCommit,
            _In_ ULONGLONG PeakPrivateCommit,
            _In_ ULONGLONG TotalCommit,
            _In_ ULONGLONG CommitLimit,
            _In_ ULONGLONG ExpectedLimit) noexcept
            : m_PrivateCommit(PrivateCommit), m_PeakPrivateCommit(PeakPrivateCommit), m_TotalCommit(TotalCommit),
              m_CommitLimit(CommitLimit), m_ExpectedLimit(ExpectedLimit)
        {
        }

        bool Agile() noexcept { return false; }

        STDMETHODIMP
        get_PrivateCommitUsage(
            _Out_ UINT64 *Value) override
        {
            *Value = m_PrivateCommit;
            return S_OK;
        }

        STDMETHODIMP
        get_PeakPrivateCommitUsage(
            _Out_ UINT64 *Value) override
        {
            *Value = m_PeakPrivateCommit;
            return S_OK;
        }

        STDMETHODIMP
        get_TotalCommitUsage(
            _Out_ UINT64 *Value) override
        {
            *Value = m_TotalCommit;
            return S_OK;
        }

        STDMETHODIMP
        get_TotalCommitLimit(
            _Out_ UINT64 *Value) override
        {
            *Value = m_CommitLimit;
            return S_OK;
        }

        STDMETHODIMP
        get_ExpectedTotalCommitLimit(
            _Out_ UINT64 *Value) override
        {
            *Value = m_ExpectedLimit;
            return S_OK;
        }

    private:
        ULONGLONG m_PrivateCommit;
        ULONGLONG m_PeakPrivateCommit;
        ULONGLONG m_TotalCommit;
        ULONGLONG m_CommitLimit;
        ULONGLONG m_ExpectedLimit;
    };

    /* Snapshot of the process working set; bound to the apartment that made it */
    class ProcessMemoryReport final : public rt::Object<ProcessMemoryReport, ws::IProcessMemoryReport>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.ProcessMemoryReport"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(ws::IProcessMemoryReport), __uuidof(IWeakReferenceSource),
                                        __uuidof(IInspectable) };
            return List;
        }

        ProcessMemoryReport(
            _In_ ULONGLONG PrivateWorkingSet,
            _In_ ULONGLONG TotalWorkingSet) noexcept : m_PrivateWorkingSet(PrivateWorkingSet), m_TotalWorkingSet(TotalWorkingSet)
        {
        }

        bool Agile() noexcept { return false; }

        STDMETHODIMP
        get_PrivateWorkingSetUsage(
            _Out_ UINT64 *Value) override
        {
            *Value = m_PrivateWorkingSet;
            return S_OK;
        }

        STDMETHODIMP
        get_TotalWorkingSetUsage(
            _Out_ UINT64 *Value) override
        {
            *Value = m_TotalWorkingSet;
            return S_OK;
        }

    private:
        ULONGLONG m_PrivateWorkingSet;
        ULONGLONG m_TotalWorkingSet;
    };

    using RmLevelHandler = wf::IEventHandler<IInspectable *>;
    using RmLimitHandler = wf::IEventHandler<ABI::Windows::System::AppMemoryUsageLimitChangingEventArgs *>;

    class MemoryManager final
        : public rt::ActivationFactory<MemoryManager, ws::IMemoryManagerStatics, ws::IMemoryManagerStatics2,
                                       ws::IMemoryManagerStatics3, ws::IMemoryManagerStatics4>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.MemoryManager"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            *Instance = nullptr;
            RoOriginateError(E_NOTIMPL, nullptr);
            return E_NOTIMPL;
        }

        /* Total commit of this process as the kernel reports it */
        STDMETHODIMP
        get_AppMemoryUsage(
            _Out_ UINT64 *Value) override
        {
            APP_MEMORY_INFORMATION Usage;

            if (!Value)
                return E_INVALIDARG;
            ZeroMemory(&Usage, sizeof(Usage));
            *Value = 0;
            if (!GetProcessInformation(GetCurrentProcess(), ProcessAppMemoryInfo, &Usage, sizeof(Usage)))
                return HRESULT_FROM_WIN32(GetLastError());
            *Value = Usage.TotalCommitUsage;
            return S_OK;
        }

        STDMETHODIMP
        get_AppMemoryUsageLimit(
            _Out_ UINT64 *Value) override
        {
            RmJobCommit Job;
            ULONGLONG Limit;
            ULONGLONG Expected;
            HRESULT Status;

            if (!Value)
                return E_INVALIDARG;
            Status = RmQueryCommit(&Job, &Limit, &Expected);
            if (FAILED(Status))
            {
                *Value = 0;
                return Status;
            }
            *Value = Limit;
            return S_OK;
        }

        /* Only the resource manager publishes the level */
        STDMETHODIMP
        get_AppMemoryUsageLevel(
            _Out_ ws::AppMemoryUsageLevel *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return RmConnect();
        }

        STDMETHODIMP
        add_AppMemoryUsageIncreased(
            _In_ RmLevelHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            HRESULT Status = RmConnect();

            if (FAILED(Status))
                return Status;
            return m_Increased.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_AppMemoryUsageIncreased(
            _In_ EventRegistrationToken Token) override
        {
            return m_Increased.Remove(Token);
        }

        STDMETHODIMP
        add_AppMemoryUsageDecreased(
            _In_ RmLevelHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            HRESULT Status = RmConnect();

            if (FAILED(Status))
                return Status;
            return m_Decreased.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_AppMemoryUsageDecreased(
            _In_ EventRegistrationToken Token) override
        {
            return m_Decreased.Remove(Token);
        }

        STDMETHODIMP
        add_AppMemoryUsageLimitChanging(
            _In_ RmLimitHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            HRESULT Status = RmConnect();

            if (FAILED(Status))
                return Status;
            return m_LimitChanging.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_AppMemoryUsageLimitChanging(
            _In_ EventRegistrationToken Token) override
        {
            return m_LimitChanging.Remove(Token);
        }

        /* The expected total commit limit is the raw job limit, not the fallback */
        STDMETHODIMP
        GetAppMemoryReport(
            _Outptr_ ws::IAppMemoryReport **Value) override
        {
            AppMemoryReport *Report;
            RmJobCommit Job;
            ULONGLONG Limit;
            ULONGLONG Expected;
            HRESULT Status;

            Status = RmQueryCommit(&Job, &Limit, &Expected);
            if (FAILED(Status))
                return Status;

            Report = new (std::nothrow) AppMemoryReport(Job.PrivateCommit,
                                                        Job.PeakPrivateCommit,
                                                        Job.PrivateCommit + Job.SharedCommit,
                                                        Limit,
                                                        Expected);
            if (!Report)
                return E_OUTOFMEMORY;
            *Value = Report;
            return S_OK;
        }

        STDMETHODIMP
        GetProcessMemoryReport(
            _Outptr_ ws::IProcessMemoryReport **Value) override
        {
            ProcessMemoryReport *Report;
            RmVmCounters Counters;
            ULONG Returned = 0;
            NTSTATUS Status;

            ZeroMemory(&Counters, sizeof(Counters));
            Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Counters, sizeof(Counters), &Returned);
            if (!NT_SUCCESS(Status))
                return RmNtResult(Status);

            Report = new (std::nothrow) ProcessMemoryReport(Counters.PrivateWorkingSetSize, Counters.Counters.WorkingSetSize);
            if (!Report)
                return E_OUTOFMEMORY;
            *Value = Report;
            return S_OK;
        }

        /* Only a connected resource manager grants a new limit */
        STDMETHODIMP
        TrySetAppMemoryUsageLimit(
            _In_ UINT64 Value,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(Value);

            *Result = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_ExpectedAppMemoryUsageLimit(
            _Out_ UINT64 *Value) override
        {
            RmJobCommit Job;
            ULONGLONG Limit;
            ULONGLONG Expected;
            HRESULT Status;

            Status = RmQueryCommit(&Job, &Limit, &Expected);
            if (SUCCEEDED(Status))
                *Value = Expected;
            return Status;
        }

    private:
        rt::EventSource<RmLevelHandler> m_Increased;
        rt::EventSource<RmLevelHandler> m_Decreased;
        rt::EventSource<RmLimitHandler> m_LimitChanging;
    };
}

HRESULT
RmCreateMemoryManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MemoryManager>(Factory);
}
