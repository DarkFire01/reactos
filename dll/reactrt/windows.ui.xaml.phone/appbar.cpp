/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Application bar proxy that mirrors a CommandBar into the phone shell app bar
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace wgdi = ABI::Windows::Graphics::Display;

namespace phone
{
    namespace
    {
        /* What the shell app bar would need from the CommandBar before it connects */
        struct AppBarOwnerState
        {
            rt::ComPtr<wuxc::ICommandBar> CommandBar;
            rt::ComPtr<IWeakReference> WeakOwner;
            rt::ComPtr<IInspectable> PrimaryCommands;
            rt::ComPtr<IInspectable> SecondaryCommands;
            DOUBLE RawPixelsPerViewPixel = 1.0;
        };

        HRESULT
        ReadOwnerState(
            _In_ IInspectable *Owner,
            _Inout_ AppBarOwnerState &State)
        {
            HRESULT Status = Owner->QueryInterface(__uuidof(wuxc::ICommandBar), State.CommandBar.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IWeakReferenceSource> WeakSource;
            Status = State.CommandBar.As(WeakSource);
            if (SUCCEEDED(Status))
                Status = WeakSource->GetWeakReference(State.WeakOwner.Put());
            if (SUCCEEDED(Status))
                Status = State.CommandBar->get_PrimaryCommands(State.PrimaryCommands.Put());
            if (SUCCEEDED(Status))
                Status = State.CommandBar->get_SecondaryCommands(State.SecondaryCommands.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wgdi::IDisplayInformationStatics> Displays;
            rt::ComPtr<IInspectable> Display;
            rt::ComPtr<wgdi::IDisplayInformation2> Scale;
            Status = GetStatics(L"Windows.Graphics.Display.DisplayInformation", Displays);
            if (SUCCEEDED(Status))
                Status = Displays->GetForCurrentView(Display.Put());
            if (SUCCEEDED(Status))
                Status = Display.As(Scale);
            return FAILED(Status) ? Status : Scale->get_RawPixelsPerViewPixel(&State.RawPixelsPerViewPixel);
        }

        /* The proxy follows the bar opening and closing until it is torn down */
        class AppBarOpenTracker
        {
        public:
            ~AppBarOpenTracker()
            {
                Detach();
            }

            HRESULT
            Attach(
                _In_ IWeakReference *WeakOwner)
            {
                rt::ComPtr<IInspectable> Owner;
                HRESULT Status = WeakOwner->Resolve(__uuidof(wuxc::IAppBar), Owner.Put());
                if (FAILED(Status) || !Owner)
                    return Status;

                Status = Owner.As(m_AppBar);
                if (FAILED(Status))
                    return Status;

                auto Opened = MakeCallback<wf::IEventHandler<IInspectable *>>([](IInspectable *, IInspectable *) -> HRESULT {
                    return S_OK;
                });
                auto Closed = MakeCallback<wf::IEventHandler<IInspectable *>>([](IInspectable *, IInspectable *) -> HRESULT {
                    return S_OK;
                });
                if (!Opened || !Closed)
                    Status = E_OUTOFMEMORY;
                if (SUCCEEDED(Status))
                    Status = m_AppBar->add_Opened(Opened.Get(), &m_OpenedToken);
                if (SUCCEEDED(Status))
                    Status = m_AppBar->add_Closed(Closed.Get(), &m_ClosedToken);
                if (FAILED(Status))
                    Detach();
                return Status;
            }

            void
            Detach()
            {
                if (!m_AppBar)
                    return;
                if (m_OpenedToken.value)
                    m_AppBar->remove_Opened(m_OpenedToken);
                if (m_ClosedToken.value)
                    m_AppBar->remove_Closed(m_ClosedToken);
                m_OpenedToken = {};
                m_ClosedToken = {};
                m_AppBar.Reset();
            }

        private:
            rt::ComPtr<wuxc::IAppBar> m_AppBar;
            EventRegistrationToken m_OpenedToken{};
            EventRegistrationToken m_ClosedToken{};
        };
    }
}

/*
 * Called by CommandBar for a phone app bar. The proxy reads the bar, then hands it to the shell
 * app bar host. Desktop has no such host, so the call ends with E_NOTIMPL once the bar has been read.
 */
extern "C"
HRESULT
WINAPI
CreateApplicationBarProxy(
    _In_ IInspectable *Owner,
    _In_ IInspectable *ClickedHandler,
    _In_ PVOID ResolveUriToFilePath,
    _COM_Outptr_ IInspectable **Proxy)
{
    if (!Proxy)
        return E_POINTER;
    *Proxy = nullptr;

    if (!Owner || !ClickedHandler || !ResolveUriToFilePath)
        return E_POINTER;

    phone::AppBarOwnerState State;
    HRESULT Status = phone::ReadOwnerState(Owner, State);
    if (FAILED(Status))
        return Status;

    phone::AppBarOpenTracker Tracker;
    Status = Tracker.Attach(State.WeakOwner.Get());
    if (FAILED(Status))
        return Status;

    /* No phone shell app bar host on this SKU */
    return E_NOTIMPL;
}
