/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     System navigation adapter of a CoreWindow when no shell window adapter is set
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "compabi.hpp"
#include "coreinput.hpp"

/*
 * Windows gets this adapter from the shell's window client adapter, which draws the title bar back
 * button and turns the close box into CloseRequested. Without a shell adapter the window answers
 * itself: back comes from the browser back command and close from WM_CLOSE.
 */

namespace
{
    using ObjectHandler = cwcomp::IInspectableEventHandler;

    struct __declspec(uuid("279c50aa-416e-4d54-babe-b1e657c583e9")) __declspec(novtable) ICwNavigationAdapter : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE get_AppViewBackButtonVisibility(wuc::AppViewBackButtonVisibility *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AppViewBackButtonVisibility(wuc::AppViewBackButtonVisibility Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BackButtonPressed(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CanHandleCloseRequested(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnNavigateBackRequest(boolean *Handled) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_BackRequested(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_BackRequested(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CloseRequested(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CloseRequested(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_FirstChanceBackRequested(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_FirstChanceBackRequested(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("eb383f2d-324c-45de-8817-4c218245bd86")) __declspec(novtable) ICwNavigationBackArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
    };

    struct __declspec(uuid("c191e857-18ee-4620-869c-9c64a71a7a88")) __declspec(novtable) ICwNavigationCloseArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Deferral) = 0;
    };

    class BackArgs final : public rt::Object<BackArgs, ICwNavigationBackArgs>
    {
    public:
        static const wchar_t *ClassName() { return L""; }

        STDMETHODIMP
        get_Handled(
            boolean *Value) override
        {
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            boolean Value) override
        {
            m_Handled = Value;
            return S_OK;
        }

    private:
        boolean m_Handled = FALSE;
    };

    /**
     * @brief A close request; the window waits for every deferral handed out, then closes unless a handler
     * marked the request handled.
     */
    class CloseArgs final : public rt::Object<CloseArgs, ICwNavigationCloseArgs>
    {
    public:
        static const wchar_t *ClassName() { return L""; }

        explicit CloseArgs(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        STDMETHODIMP
        get_Handled(
            boolean *Value) override
        {
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            boolean Value) override
        {
            m_Handled = Value;
            return S_OK;
        }

        STDMETHODIMP
        GetDeferral(
            wf::IDeferral **Deferral) override;

        bool Deferred() const noexcept { return m_Deferred; }
        bool Handled() const noexcept { return m_Handled != FALSE; }

        /* The raising code holds one count; the last count dropped closes the window when the request went unhandled */
        void
        Finish()
        {
            if (m_Pending.fetch_sub(1) != 1)
                return;
            if (!m_Handled && IsWindow(m_Window))
            {
                SetPropW(m_Window, L"Windows.UI.Core.CloseApproved", reinterpret_cast<HANDLE>(1));
                PostMessageW(m_Window, WM_CLOSE, 0, 0);
            }
        }

        void
        Take() noexcept
        {
            m_Pending.fetch_add(1);
            m_Deferred = true;
        }

    private:
        HWND m_Window;
        boolean m_Handled = FALSE;
        bool m_Deferred = false;
        std::atomic<LONG> m_Pending{ 1 };
    };

    class CloseDeferral final : public rt::Object<CloseDeferral, wf::IDeferral, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Deferral"; }

        explicit CloseDeferral(
            _In_ CloseArgs *Args) noexcept : m_Args(Args)
        {
        }

        STDMETHODIMP
        Complete() override
        {
            rt::ComPtr<CloseArgs> Args = std::exchange(m_Args, nullptr);
            if (Args)
                Args->Finish();
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            return Complete();
        }

    private:
        rt::ComPtr<CloseArgs> m_Args;
    };

    HRESULT
    CloseArgs::GetDeferral(
        wf::IDeferral **Deferral)
    {
        rt::ComPtr<CloseDeferral> Created = rt::Make<CloseDeferral>(this);
        if (!Created)
            return E_OUTOFMEMORY;
        Take();
        *Deferral = static_cast<wf::IDeferral *>(Created.Detach());
        return S_OK;
    }

    /** @brief What SystemNavigationManager talks to on a CoreWindow that has no shell window adapter */
    class NavigationAdapter final : public rt::Object<NavigationAdapter, IInspectable, ICwNavigationAdapter>
    {
    public:
        static const wchar_t *ClassName() { return L""; }

        /* Without the shell adapter Windows draws no back button and reports Visible */
        STDMETHODIMP
        get_AppViewBackButtonVisibility(
            wuc::AppViewBackButtonVisibility *Value) override
        {
            *Value = wuc::AppViewBackButtonVisibility_Visible;
            return S_OK;
        }

        STDMETHODIMP
        put_AppViewBackButtonVisibility(
            wuc::AppViewBackButtonVisibility Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

        STDMETHODIMP
        put_BackButtonPressed(
            boolean Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

        STDMETHODIMP
        put_CanHandleCloseRequested(
            boolean Value) override
        {
            m_CanHandleClose = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        OnNavigateBackRequest(
            boolean *Handled) override
        {
            *Handled = RaiseBack();
            return S_OK;
        }

        STDMETHODIMP
        add_BackRequested(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Back.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_BackRequested(
            EventRegistrationToken Token) override
        {
            return m_Back.Remove(Token);
        }

        STDMETHODIMP
        add_CloseRequested(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Close.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_CloseRequested(
            EventRegistrationToken Token) override
        {
            return m_Close.Remove(Token);
        }

        STDMETHODIMP
        add_FirstChanceBackRequested(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_FirstBack.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_FirstChanceBackRequested(
            EventRegistrationToken Token) override
        {
            return m_FirstBack.Remove(Token);
        }

        /* First chance handlers see the request before the others; one that takes it ends it */
        bool
        RaiseBack()
        {
            rt::ComPtr<BackArgs> Args = rt::Make<BackArgs>();
            boolean Handled = FALSE;

            if (!Args)
                return false;
            m_FirstBack.Invoke(Identity(), static_cast<IInspectable *>(Args.Get()));
            Args->get_Handled(&Handled);
            if (!Handled)
            {
                m_Back.Invoke(Identity(), static_cast<IInspectable *>(Args.Get()));
                Args->get_Handled(&Handled);
            }
            return Handled != FALSE;
        }

        /* True keeps the window open, for now or for good */
        bool
        RaiseClose(
            _In_ HWND Window)
        {
            if (GetPropW(Window, L"Windows.UI.Core.CloseApproved"))
            {
                RemovePropW(Window, L"Windows.UI.Core.CloseApproved");
                return false;
            }
            if (!m_CanHandleClose || m_Close.Empty())
                return false;

            rt::ComPtr<CloseArgs> Args = rt::Make<CloseArgs>(Window);
            if (!Args)
                return false;
            m_Close.Invoke(Identity(), static_cast<IInspectable *>(Args.Get()));
            if (Args->Deferred())
            {
                Args->Finish();
                return true;
            }
            return Args->Handled();
        }

    private:
        bool m_CanHandleClose = false;
        rt::EventSource<ObjectHandler> m_Back{ rt::EventWrap::Direct };
        rt::EventSource<ObjectHandler> m_FirstBack{ rt::EventWrap::Direct };
        rt::EventSource<ObjectHandler> m_Close{ rt::EventWrap::Direct };
    };

    NavigationAdapter *
    AdapterOf(
        _In_ IUnknown *Adapter)
    {
        rt::ComPtr<ICwNavigationAdapter> Navigation;
        if (FAILED(Adapter->QueryInterface(__uuidof(ICwNavigationAdapter), Navigation.PutVoid())))
            return nullptr;
        return static_cast<NavigationAdapter *>(Navigation.Get());
    }
}

HRESULT
CwCreateNavigationAdapter(
    _Outptr_ IUnknown **Adapter) noexcept
{
    rt::ComPtr<NavigationAdapter> Created = rt::Make<NavigationAdapter>();

    *Adapter = nullptr;
    if (!Created)
        return E_OUTOFMEMORY;
    *Adapter = static_cast<ICwNavigationAdapter *>(Created.Detach());
    return S_OK;
}

BOOL
CwNavigationBack(
    _In_ IUnknown *Adapter) noexcept
{
    NavigationAdapter *Navigation = AdapterOf(Adapter);
    return Navigation && Navigation->RaiseBack();
}

BOOL
CwNavigationClose(
    _In_ IUnknown *Adapter,
    _In_ HWND Window) noexcept
{
    NavigationAdapter *Navigation = AdapterOf(Adapter);
    return Navigation && Navigation->RaiseClose(Window);
}
