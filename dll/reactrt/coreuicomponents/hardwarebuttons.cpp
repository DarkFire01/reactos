/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Phone.UI.Input.HardwareButtons and its event arguments
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

namespace ABI::Windows::Phone::UI::Input
{
    class BackPressedEventArgs;
    class CameraEventArgs;

    struct __declspec(uuid("f6f555ff-64ec-42a2-b93b-2fbc0c36a121")) __declspec(novtable) IBackPressedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
    };

    struct __declspec(uuid("b4063bda-201f-473d-bc69-e9e4ac57c9d0")) __declspec(novtable) ICameraEventArgs : IInspectable
    {
    };
}

namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("cb5bc6b5-eee7-57a8-9563-eb0b2b8eb11f")) __declspec(novtable)
        IEventHandler<ABI::Windows::Phone::UI::Input::BackPressedEventArgs *>
        : IEventHandler_impl<Internal::AggregateType<ABI::Windows::Phone::UI::Input::BackPressedEventArgs *,
                                                     ABI::Windows::Phone::UI::Input::IBackPressedEventArgs *>>
    {
    };

    template <>
    struct __declspec(uuid("f5a60452-1495-5198-9c7c-758ddfe6613b")) __declspec(novtable)
        IEventHandler<ABI::Windows::Phone::UI::Input::CameraEventArgs *>
        : IEventHandler_impl<Internal::AggregateType<ABI::Windows::Phone::UI::Input::CameraEventArgs *,
                                                     ABI::Windows::Phone::UI::Input::ICameraEventArgs *>>
    {
    };
}

namespace ABI::Windows::Phone::UI::Input
{
    using BackPressedHandler = wf::IEventHandler<BackPressedEventArgs *>;
    using CameraHandler = wf::IEventHandler<CameraEventArgs *>;

    struct __declspec(uuid("594b8780-da66-4fd8-a776-7506bd0cbfa7")) __declspec(novtable) IHardwareButtonsStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_BackPressed(BackPressedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_BackPressed(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("39c6c274-993f-40dd-854c-831a8934b92e")) __declspec(novtable) IHardwareButtonsStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_CameraHalfPressed(CameraHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CameraHalfPressed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CameraPressed(CameraHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CameraPressed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CameraReleased(CameraHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CameraReleased(EventRegistrationToken Token) = 0;
    };
}

namespace wpui = ABI::Windows::Phone::UI::Input;

namespace
{
    /* Handlers live for the process, shared by every factory instance; nothing raises them on desktop */
    rt::EventSource<wpui::BackPressedHandler> CuiBackPressed;
    rt::EventSource<wpui::CameraHandler> CuiCameraHalfPressed;
    rt::EventSource<wpui::CameraHandler> CuiCameraPressed;
    rt::EventSource<wpui::CameraHandler> CuiCameraReleased;

    class CuiHardwareButtonsFactory final
        : public rt::ActivationFactory<CuiHardwareButtonsFactory, wpui::IHardwareButtonsStatics, wpui::IHardwareButtonsStatics2>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.Phone.UI.Input.HardwareButtons"; }

        CuiHardwareButtonsFactory() noexcept
        {
            InitializeCriticalSection(&m_CameraLock);
        }

        ~CuiHardwareButtonsFactory()
        {
            DeleteCriticalSection(&m_CameraLock);
        }

        /* IHardwareButtonsStatics; the back key only reaches apps through the phone navigation client */
        STDMETHODIMP
        add_BackPressed(
            _In_ wpui::BackPressedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return CuiBackPressed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_BackPressed(
            _In_ EventRegistrationToken Token) override
        {
            return CuiBackPressed.Remove(Token);
        }

        /* IHardwareButtonsStatics2 */
        STDMETHODIMP
        add_CameraHalfPressed(
            _In_ wpui::CameraHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddCamera(CuiCameraHalfPressed, Handler, Token);
        }

        STDMETHODIMP
        remove_CameraHalfPressed(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveCamera(CuiCameraHalfPressed, Token);
        }

        STDMETHODIMP
        add_CameraPressed(
            _In_ wpui::CameraHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddCamera(CuiCameraPressed, Handler, Token);
        }

        STDMETHODIMP
        remove_CameraPressed(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveCamera(CuiCameraPressed, Token);
        }

        STDMETHODIMP
        add_CameraReleased(
            _In_ wpui::CameraHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddCamera(CuiCameraReleased, Handler, Token);
        }

        STDMETHODIMP
        remove_CameraReleased(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveCamera(CuiCameraReleased, Token);
        }

    private:
        /* The add always reports success once the arguments are good */
        HRESULT
        AddCamera(
            _Inout_ rt::EventSource<wpui::CameraHandler> &Source,
            _In_ wpui::CameraHandler *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            if (!Handler || !Token)
                return E_INVALIDARG;

            EnterCriticalSection(&m_CameraLock);
            m_CameraListeners++;
            Source.Add(Handler, Token);
            LeaveCriticalSection(&m_CameraLock);
            return S_OK;
        }

        /* Every successful remove drops a listener, known token or not */
        HRESULT
        RemoveCamera(
            _Inout_ rt::EventSource<wpui::CameraHandler> &Source,
            _In_ EventRegistrationToken Token)
        {
            EnterCriticalSection(&m_CameraLock);
            const HRESULT Status = Source.Remove(Token);
            if (SUCCEEDED(Status))
                m_CameraListeners--;
            LeaveCriticalSection(&m_CameraLock);
            return Status;
        }

        /* Desktop has no shell chrome button API, so the count never turns into a button registration */
        CRITICAL_SECTION m_CameraLock;
        LONG m_CameraListeners = 0;
    };
}

HRESULT
CuiCreateHardwareButtonsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiHardwareButtonsFactory>(Factory);
}
