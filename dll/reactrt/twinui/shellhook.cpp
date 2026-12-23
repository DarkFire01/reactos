/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shell hook service: hands HSHELL notifications to shell components
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"

namespace
{
    /* Shell hook codes the service knows, in ascending order; a code's index is its bit in a sink's mask */
    constexpr UINT_PTR KnownCodes[] = {
        1, 2, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25,
        26, 27, 28, 29, 30, 32, 33, 34, 35, 36, 38, 39, 40, 50, 53, 54, 55, 32772, 32774, 65533, 65534, 65535
    };

    static_assert(ARRAYSIZE(KnownCodes) <= 64, "A mask holds one bit per known code");

    /* Mask of the known codes among an ascending list; codes out of order or unknown are skipped */
    ULONGLONG
    MaskOfCodes(
        _In_reads_(Count) const UINT_PTR *Codes,
        _In_ UINT Count)
    {
        ULONGLONG Mask = 0;
        size_t Known = 0;
        UINT Next = 0;

        while (Next < Count && Known < ARRAYSIZE(KnownCodes))
        {
            if (KnownCodes[Known] < Codes[Next])
            {
                Known++;
                continue;
            }
            if (KnownCodes[Known] == Codes[Next])
                Mask |= 1ULL << Known++;
            Next++;
        }
        return Mask;
    }

    ULONGLONG
    MaskOfCode(
        _In_ UINT_PTR Code)
    {
        return MaskOfCodes(&Code, 1);
    }

    bool
    IsAgile(
        _In_ IUnknown *Object)
    {
        rt::ComPtr<IUnknown> Agile;
        return SUCCEEDED(Object->QueryInterface(IID_IAgileObject, Agile.PutVoid()));
    }

    class ShellHookService final
        : public ish::Component<ShellHookService, IImmersiveShellHookService, IImmersiveWindowMessageNotification>
    {
    public:
        ShellHookService() noexcept : m_ThreadId(GetCurrentThreadId())
        {
        }

        HRESULT
        Initialize() noexcept
        {
            m_ShellHookMessage = RegisterWindowMessageW(L"SHELLHOOK");
            m_AppIdMessage = RegisterWindowMessageW(L"UpdateDesktopAppID");
            m_ReplaceMessage = RegisterWindowMessageW(L"SysFrostedWindow");
            if (!m_ShellHookMessage || !m_AppIdMessage || !m_ReplaceMessage)
            {
                const DWORD Error = GetLastError();
                return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            }
            return m_Services.Add(SID_ShellHookService);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            HRESULT Status;

            m_Messages.Reset();
            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;

            IImmersiveWindowMessageNotification *Sink = this;
            const UINT Messages[] = { m_ShellHookMessage, m_AppIdMessage, m_ReplaceMessage };
            for (size_t Index = 0; Index < ARRAYSIZE(Messages); Index++)
            {
                Status = m_Messages->Register(Messages[Index], Sink, &m_MessageCookies[Index]);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            UNREFERENCED_PARAMETER(Shell);

            if (m_Messages)
            {
                /* Only the first two registrations are dropped, as on Windows */
                if (m_MessageCookies[0])
                    m_Messages->Unregister(m_MessageCookies[0]);
                if (m_MessageCookies[1])
                    m_Messages->Unregister(m_MessageCookies[1]);
                m_Messages.Reset();
            }
            return S_OK;
        }

        STDMETHODIMP
        Register(
            const UINT_PTR *Codes,
            UINT Count,
            IImmersiveShellHookNotification *Sink,
            DWORD *Cookie) override
        {
            if (!Sink || !Cookie)
                return E_INVALIDARG;
            if (GetCurrentThreadId() != m_ThreadId && !IsAgile(Sink))
                return E_INVALIDARG;

            const ULONGLONG Mask = Count ? MaskOfCodes(Codes, Count) : 0;
            std::lock_guard Lock(m_Lock);
            size_t Slot = 0;

            *Cookie = 0;
            while (Slot < m_Sinks.size() && m_Sinks[Slot].Target)
                Slot++;
            try
            {
                if (Slot == m_Sinks.size())
                    m_Sinks.emplace_back();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            m_Sinks[Slot].Mask = Mask;
            m_Sinks[Slot].Target = Sink;
            m_Mask |= Mask;
            *Cookie = static_cast<DWORD>(Slot + 1);
            return S_OK;
        }

        STDMETHODIMP
        Unregister(
            DWORD Cookie) override
        {
            std::lock_guard Lock(m_Lock);
            ULONGLONG Mask = 0;

            if (!Cookie || Cookie > m_Sinks.size() || !m_Sinks[Cookie - 1].Target)
                return E_INVALIDARG;
            m_Sinks[Cookie - 1].Target.Reset();
            for (const Sink &Item : m_Sinks)
            {
                if (Item.Target)
                    Mask |= Item.Mask;
            }
            m_Mask = Mask;
            return S_OK;
        }

        STDMETHODIMP
        PostShellHookMessage(
            WPARAM Code,
            LPARAM Param) override
        {
            if ((m_Mask & MaskOfCode(Code)) && m_Messages)
                m_Messages->PostMessageW(m_ShellHookMessage, Code, Param);
            return S_OK;
        }

        STDMETHODIMP
        SetTargetWindowForSerialization(
            HWND Window) override
        {
            m_Target = Window;
            return S_OK;
        }

        STDMETHODIMP
        PostShellHookMessageWithSerialization(
            WPARAM Code,
            LPARAM Param) override
        {
            if (!m_Target)
                return PostShellHookMessage(Code, Param);
            if (m_Mask & MaskOfCode(Code))
                ::PostMessageW(m_Target, m_ShellHookMessage, Code, Param);
            return S_OK;
        }

        STDMETHODIMP
        UpdateWindowApplicationId(
            HWND Window,
            PCWSTR ApplicationId) override
        {
            PWSTR Copy = nullptr;
            HRESULT Status;

            if (!m_Messages)
                return E_UNEXPECTED;
            Status = SHStrDupW(ApplicationId, &Copy);
            if (FAILED(Status))
                return Status;
            Status = m_Messages->PostMessageW(m_AppIdMessage, reinterpret_cast<WPARAM>(Window), reinterpret_cast<LPARAM>(Copy));
            if (FAILED(Status))
                CoTaskMemFree(Copy);
            return Status;
        }

        STDMETHODIMP
        HandleWindowReplacement(
            HWND Old,
            HWND New) override
        {
            if (!m_Messages)
                return E_UNEXPECTED;
            return m_Messages->PostMessageW(m_ReplaceMessage, reinterpret_cast<WPARAM>(Old), reinterpret_cast<LPARAM>(New));
        }

        STDMETHODIMP_(BOOL)
        IsExecutionOnSerializedThread() override
        {
            return GetWindowThreadProcessId(m_Target, nullptr) == GetCurrentThreadId();
        }

        /* Direct delivery belongs to the HSHELL_IAM_Delivery path, which is off here as on retail builds */
        STDMETHODIMP
        InvokeShellHookMessage(
            WPARAM Code,
            LPARAM Param) override
        {
            UNREFERENCED_PARAMETER(Code);
            UNREFERENCED_PARAMETER(Param);
            return S_OK;
        }

        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            if (Message == m_ShellHookMessage)
            {
                Deliver(WParam, LParam);
            }
            else if (Message == m_AppIdMessage)
            {
                /* IClassicWindowManager, which takes these two messages, is not in ReactOS yet */
                CoTaskMemFree(reinterpret_cast<PVOID>(LParam));
            }
            return S_OK;
        }

    private:
        struct Sink
        {
            ULONGLONG Mask = 0;
            rt::ComPtr<IImmersiveShellHookNotification> Target;
        };

        VOID
        Deliver(
            _In_ WPARAM Code,
            _In_ LPARAM Param)
        {
            const ULONGLONG Bit = MaskOfCode(Code);
            std::lock_guard Lock(m_Lock);

            if (!Bit)
                return;
            for (size_t Index = 0; Index < m_Sinks.size(); Index++)
            {
                rt::ComPtr<IImmersiveShellHookNotification> Target = m_Sinks[Index].Target;
                if (Target && (m_Sinks[Index].Mask & Bit))
                    Target->OnShellHookMessage(Code, Param);
            }
        }

        std::recursive_mutex m_Lock;
        std::vector<Sink> m_Sinks;
        ULONGLONG m_Mask = 0;
        DWORD m_ThreadId;
        HWND m_Target = nullptr;
        UINT m_ShellHookMessage = 0;
        UINT m_AppIdMessage = 0;
        UINT m_ReplaceMessage = 0;
        DWORD m_MessageCookies[3] = { 0, 0, 0 };
        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
    };
}

HRESULT
CreateShellHookService(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<ShellHookService>(Iid, Result);
}
