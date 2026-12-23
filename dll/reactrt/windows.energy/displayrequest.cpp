/*
 * PROJECT:     ReactOS Windows Energy Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.Display.DisplayRequest
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "energy.hpp"

#include <appmodel.h>
#include <mutex>

namespace
{
    namespace wsd = ABI::Windows::System::Display;

    WCHAR DefaultReason[] = L"Windows Display Request WinRT.";
    WCHAR NoPackageReason[] = L"The process has no package identity.";

    /*
     * The one power request of the process. Every DisplayRequest that is active counts once; the first
     * creates the request and holds the display and the system on, the last lets both go.
     */
    class ProcessDisplayRequest
    {
    public:
        HRESULT
        Acquire(VOID)
        {
            std::scoped_lock Lock(m_Lock);

            if (!m_Request)
            {
                const HRESULT Status = Create();
                if (FAILED(Status))
                    return Status;
            }
            if (m_Count == MAXULONG)
                return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            m_Count++;
            return S_OK;
        }

        HRESULT
        Release(VOID)
        {
            std::scoped_lock Lock(m_Lock);

            if (!m_Request || m_Count == 0)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (--m_Count == 0)
                Destroy();
            return S_OK;
        }

    private:
        HRESULT
        Create(VOID)
        {
            REASON_CONTEXT Context = {};
            PWSTR Family = nullptr;
            PWSTR Reason = DefaultReason;
            const HINSTANCE Module = EnInstance();

            Context.Version = POWER_REQUEST_CONTEXT_VERSION;
            if (Module)
            {
                /* The localized reason names the package, or says why there is none */
                UINT32 Length = 0;
                LONG Error = GetCurrentPackageFamilyName(&Length, nullptr);
                if (Error == ERROR_INSUFFICIENT_BUFFER)
                {
                    Family = static_cast<PWSTR>(LocalAlloc(LMEM_FIXED, Length * sizeof(*Family)));
                    if (Family && GetCurrentPackageFamilyName(&Length, Family) == ERROR_SUCCESS)
                        Reason = Family;
                }
                else if (Error == APPMODEL_ERROR_NO_PACKAGE)
                {
                    Reason = NoPackageReason;
                }

                Context.Flags = POWER_REQUEST_CONTEXT_DETAILED_STRING;
                Context.Reason.Detailed.LocalizedReasonModule = Module;
                Context.Reason.Detailed.LocalizedReasonId = IDS_DISPLAY_REQUEST_REASON;
                Context.Reason.Detailed.ReasonStringCount = 1;
                Context.Reason.Detailed.ReasonStrings = &Reason;
            }
            else
            {
                Context.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
                Context.Reason.SimpleReasonString = DefaultReason;
            }

            HRESULT Status = S_OK;
            m_Request = PowerCreateRequest(&Context);
            if (m_Request == INVALID_HANDLE_VALUE)
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                m_Request = nullptr;
            }
            if (Family)
                LocalFree(Family);
            if (FAILED(Status))
                return Status;

            Take();
            return S_OK;
        }

        /* Display first, then system; without both neither is kept */
        VOID
        Take(VOID)
        {
            if (!PowerSetRequest(m_Request, PowerRequestDisplayRequired))
                return;
            if (!PowerSetRequest(m_Request, PowerRequestSystemRequired))
            {
                PowerClearRequest(m_Request, PowerRequestDisplayRequired);
                return;
            }
            m_Held = true;
        }

        VOID
        Destroy(VOID)
        {
            if (m_Held)
            {
                PowerClearRequest(m_Request, PowerRequestDisplayRequired);
                PowerClearRequest(m_Request, PowerRequestSystemRequired);
                m_Held = false;
            }
            CloseHandle(m_Request);
            m_Request = nullptr;
        }

        std::mutex m_Lock;
        HANDLE m_Request = nullptr;
        ULONG m_Count = 0;
        bool m_Held = false;
    };

    ProcessDisplayRequest ProcessRequest;

    /* Bound to the thread that made it, as Windows registers the class single threaded */
    class DisplayRequest final : public rt::Object<DisplayRequest, wsd::IDisplayRequest, rt::Cloaked<INoMarshal>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.Display.DisplayRequest"; }
        static bool Agile() noexcept { return false; }

        ~DisplayRequest()
        {
            if (m_Count != 0)
                ProcessRequest.Release();
        }

        STDMETHODIMP
        RequestActive() override
        {
            std::scoped_lock Lock(m_Lock);

            if (m_Count == MAXLONG)
                return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            if (m_Count == 0)
            {
                const HRESULT Status = ProcessRequest.Acquire();
                if (FAILED(Status))
                    return Status;
            }
            m_Count++;
            return S_OK;
        }

        STDMETHODIMP
        RequestRelease() override
        {
            std::scoped_lock Lock(m_Lock);

            if (m_Count <= 0)
                return E_ILLEGAL_METHOD_CALL;
            if (--m_Count == 0)
                return ProcessRequest.Release();
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        LONG m_Count = 0;
    };

    class DisplayRequestFactory final : public rt::ActivationFactory<DisplayRequestFactory>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.Display.DisplayRequest"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) DisplayRequest(), Instance);
        }
    };
}

HRESULT
EnCreateDisplayRequestFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DisplayRequestFactory>(Factory);
}
