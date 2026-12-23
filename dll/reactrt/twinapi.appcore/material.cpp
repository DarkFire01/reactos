/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Material properties for XAML content roots
 */

#include "appcore.hpp"
#include "material.hpp"

namespace
{
    using namespace material;

    class MaterialProperties final : public rt::Object<MaterialProperties, IMaterialValues, IMaterialUpdate>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static PCWSTR ClassName() noexcept { return L"Windows.UI.CustomMaterialProperties"; }

        explicit MaterialProperties(
            _In_ UINT32 Initial = 0) noexcept :
            m_First(Initial), m_Second(Initial)
        {
        }

        STDMETHODIMP
        GetFirst(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_First.load();
            return S_OK;
        }

        STDMETHODIMP
        GetSecond(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Second.load();
            return S_OK;
        }

        STDMETHODIMP
        SetFirst(
            _In_ UINT32 Value) override
        {
            return Update(m_First, Value);
        }

        STDMETHODIMP
        SetSecond(
            _In_ UINT32 Value) override
        {
            return Update(m_Second, Value);
        }

        STDMETHODIMP
        add_Changed(
            _In_ IMaterialChanged *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Changed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Changed(
            _In_ EventRegistrationToken Token) override
        {
            return m_Changed.Remove(Token);
        }

    private:
        static VOID
        CALLBACK
        Notify(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _In_ PVOID Context)
        {
            UNREFERENCED_PARAMETER(Instance);
            auto Self = rt::Adopt(static_cast<MaterialProperties *>(Context));
            HRESULT Status = RoInitialize(RO_INIT_MULTITHREADED);
            if (SUCCEEDED(Status))
            {
                Self->m_Changed.Invoke(Self->Identity(), nullptr);
                RoUninitialize();
            }
        }

        HRESULT
        Update(
            _Inout_ std::atomic<UINT32> &Property,
            _In_ UINT32 Value)
        {
            if (Property.exchange(Value) == Value || m_Changed.Empty())
                return S_OK;

            AddRef();
            if (TrySubmitThreadpoolCallback(Notify, this, nullptr))
                return S_OK;

            DWORD Error = GetLastError();
            Release();
            return HRESULT_FROM_WIN32(Error);
        }

        std::atomic<UINT32> m_First;
        std::atomic<UINT32> m_Second;
        rt::EventSource<IMaterialChanged> m_Changed;
    };

    class MaterialDefaults final : public rt::ActivationFactory<MaterialDefaults, IMaterialDefaults>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.UI.MaterialProperties"; }

        STDMETHODIMP
        GetDefault(
            _Outptr_ IMaterialValues **Values) override
        {
            return rt::MakeAs<IMaterialValues>(new (std::nothrow) MaterialProperties(1), Values);
        }
    };

    class MaterialFactory final : public rt::ActivationFactory<MaterialFactory>
    {
    public:
        static PCWSTR ClassName() noexcept { return MaterialProperties::ClassName(); }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) MaterialProperties(), Instance);
        }
    };
}

HRESULT
AcCreateMaterialDefaults(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MaterialDefaults>(Factory);
}

HRESULT
AcCreateMaterialFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MaterialFactory>(Factory);
}
