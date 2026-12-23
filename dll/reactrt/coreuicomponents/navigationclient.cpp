/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Phone.UI.Core.CoreNavigationClient and ImmersiveNavigationClient
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

/* Phone navigation client handed out by the immersive factory; only its IID is used here */
struct __declspec(uuid("ebbfa3db-3082-4346-8f16-55acefc07f10")) __declspec(novtable) ICuiNavigationClient : IUnknown
{
};

/* Factory interface of the immersive navigation client */
struct __declspec(uuid("dba869da-c1c7-4a0d-a705-daaac1397e51")) __declspec(novtable) ICuiImmersiveNavigationFactory : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Create(INT32 ViewKind, DWORD ViewId, ICuiNavigationClient **Client) = 0;
};

namespace
{
    /*
     * Brings up a navigation client on the calling thread the way the phone shell expects. Each step
     * fails the way it would on Windows desktop; the last one needs the CoreUI client runtime.
     */
    HRESULT
    CuiStartNavigationClient(
        _In_ bool CoreClient)
    {
        rt::ComPtr<wuc::ICoreWindowStatic> Statics;
        rt::ComPtr<wuc::ICoreWindow> Window;
        rt::ComPtr<ICoreWindowInterop> Interop;
        rt::ComPtr<ICoreWindowAdapterInterop> Adapters;
        rt::ComPtr<IUnknown> Session;
        rt::ComPtr<IUnknown> Client;
        const rt::StringReference Name(L"Windows.UI.Core.CoreWindow");
        HWND WindowHandle = nullptr;

        HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid());
        if (FAILED(Status))
            return Status;

        Status = Statics->GetForCurrentThread(Window.Put());
        if (FAILED(Status))
            return Status;
        if (!Window)
            return RPC_E_WRONG_THREAD;

        Status = Window.As(Interop);
        if (FAILED(Status))
            return Status;
        Status = Interop->get_WindowHandle(&WindowHandle);
        if (FAILED(Status))
            return Status;

        /* The core client hooks itself into the window's adapters before talking to the server */
        if (CoreClient)
        {
            Status = Window.As(Adapters);
            if (FAILED(Status))
                return Status;
        }

        Status = CoreUICreate(Session.Put());
        if (FAILED(Status))
            return Status;

        Status = CoreUIClientCreate(Client.PutVoid());
        if (FAILED(Status))
            return Status;

        /* Desktop has no navigation server to create the client view on */
        return E_NOTIMPL;
    }

    class CuiCoreNavigationClientFactory final : public rt::ActivationFactory<CuiCoreNavigationClientFactory>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.Phone.UI.Core.CoreNavigationClient"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return CuiStartNavigationClient(true);
        }
    };

    class CuiImmersiveNavigationClientFactory final
        : public rt::ActivationFactory<CuiImmersiveNavigationClientFactory, ICuiImmersiveNavigationFactory>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.Phone.UI.Core.ImmersiveNavigationClient"; }

        STDMETHODIMP
        Create(
            _In_ INT32 ViewKind,
            _In_ DWORD ViewId,
            _Outptr_ ICuiNavigationClient **Client) override
        {
            UNREFERENCED_PARAMETER(ViewKind);
            UNREFERENCED_PARAMETER(ViewId);
            UNREFERENCED_PARAMETER(Client);

            /* The out pointer is only written on success */
            return CuiStartNavigationClient(false);
        }
    };
}

HRESULT
CuiCreateCoreNavigationClientFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiCoreNavigationClientFactory>(Factory);
}

HRESULT
CuiCreateImmersiveNavigationClientFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiImmersiveNavigationClientFactory>(Factory);
}
