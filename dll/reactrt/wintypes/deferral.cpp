/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation.Deferral and Windows.Foundation.GuidHelper
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

namespace wf = ABI::Windows::Foundation;

namespace
{
    /* Calls its handler exactly once: on Complete, on Close, or when the last reference goes */
    class Deferral final : public rt::Object<Deferral, wf::IDeferral, wf::IClosable>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Deferral"; }

        explicit Deferral(
            wf::IDeferralCompletedHandler *Handler) noexcept : m_Handler(Handler)
        {
        }

        ~Deferral()
        {
            Finish();
        }

        STDMETHODIMP
        Complete() override
        {
            return Finish() ? S_OK : RO_E_CLOSED;
        }

        STDMETHODIMP
        Close() override
        {
            Finish();
            return S_OK;
        }

    private:
        /* False when the handler has already run */
        bool
        Finish()
        {
            if (m_Done.exchange(true))
                return false;
            rt::ComPtr<wf::IDeferralCompletedHandler> Handler = std::move(m_Handler);
            if (Handler)
                Handler->Invoke();
            return true;
        }

        std::atomic<bool> m_Done{ false };
        rt::ComPtr<wf::IDeferralCompletedHandler> m_Handler;
    };

    class DeferralFactory final : public rt::ActivationFactory<DeferralFactory, wf::IDeferralFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Deferral"; }

        STDMETHODIMP
        Create(
            wf::IDeferralCompletedHandler *Handler,
            wf::IDeferral **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!Handler)
                return E_POINTER;
            return rt::MakeAs<wf::IDeferral>(new (std::nothrow) Deferral(Handler), Result);
        }
    };

    /* Answers its own class name and offers weak references without listing them, unlike the other factories */
    class GuidHelperFactory final : public rt::Object<GuidHelperFactory, IActivationFactory, wf::IGuidHelperStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.GuidHelper"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(IActivationFactory), __uuidof(wf::IGuidHelperStatics) };
            return List;
        }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        CreateNewGuid(
            GUID *Result) override
        {
            if (!Result)
                return E_POINTER;
            return CoCreateGuid(Result);
        }

        STDMETHODIMP
        get_Empty(
            GUID *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = GUID_NULL;
            return S_OK;
        }

        STDMETHODIMP
        Equals(
            const GUID *Target,
            const GUID *Value,
            boolean *Result) override
        {
            if (!Target || !Value || !Result)
                return E_POINTER;
            *Result = memcmp(Target, Value, sizeof(*Target)) == 0;
            return S_OK;
        }
    };
}

HRESULT
WtCreateDeferralFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DeferralFactory>(Factory);
}

HRESULT
WtCreateGuidHelperFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<GuidHelperFactory>(Factory);
}
