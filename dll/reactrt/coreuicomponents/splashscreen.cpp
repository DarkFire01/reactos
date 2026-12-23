/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     UAP splash screen events object handed to activated apps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

#include <new>

namespace waa = ABI::Windows::ApplicationModel::Activation;

namespace
{
    /* No splash window is shown, so the image location stays empty and Dismissed has nothing to report */
    class CuiUapSplashScreen final : public rt::Object<CuiUapSplashScreen, waa::ISplashScreen>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Activation.SplashScreen"; }

        STDMETHODIMP
        get_ImageLocation(
            _Out_ wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wf::Rect{};
            return S_OK;
        }

        STDMETHODIMP
        add_Dismissed(
            _In_ wf::ITypedEventHandler<waa::SplashScreen *, IInspectable *> *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Dismissed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Dismissed(
            _In_ EventRegistrationToken Token) override
        {
            return m_Dismissed.Remove(Token);
        }

    private:
        rt::EventSource<wf::ITypedEventHandler<waa::SplashScreen *, IInspectable *>> m_Dismissed;
    };

    class CuiSplashScreenFactory final : public IClassFactory
    {
    public:
        CuiSplashScreenFactory() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~CuiSplashScreenFactory()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IClassFactory))
            {
                *Object = static_cast<IClassFactory *>(this);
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

        STDMETHODIMP
        CreateInstance(
            _In_opt_ IUnknown *Outer,
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
            {
                RoOriginateError(CLASS_E_NOAGGREGATION, nullptr);
                return CLASS_E_NOAGGREGATION;
            }

            CuiUapSplashScreen *Created = new (std::nothrow) CuiUapSplashScreen();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->QueryInterface(Iid, Object);
            Created->Release();
            return Status;
        }

        STDMETHODIMP
        LockServer(
            _In_ BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
    };
}

const CLSID CLSID_CuiUapSplashScreenEvents = { 0x3ec569dc, 0x6fb5, 0x45d1, { 0x8b, 0x46, 0xe1, 0x22, 0xd2, 0x79, 0x62, 0xe9 } };

HRESULT
CuiGetSplashScreenClassObject(
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept
{
    CuiSplashScreenFactory *Factory = new (std::nothrow) CuiSplashScreenFactory();
    if (!Factory)
        return E_OUTOFMEMORY;
    const HRESULT Status = Factory->QueryInterface(Iid, Object);
    Factory->Release();
    return Status;
}
