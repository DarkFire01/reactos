/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input.KeyboardDeliveryInterceptor, keys taken from a CoreWindow while it is in the foreground
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "uiabi.hpp"

namespace
{
    typedef BOOL (WINAPI *PFN_KEYBOARD_INTERCEPT)(HWND Window, BOOL Enable);

    const WCHAR AccessMessage[] =
        L"Access to IsInterceptionEnabledWhenInForeground requires the inputForegroundObservation capability to be defined in the app manifest";
    const WCHAR HandledMessage[] = L"This event must be handled. Re-injection of keyboard input not supported for this object";
    const WCHAR UiThreadMessage[] = L"This API must be called from a UI thread.";

    /* Intercepted keys never reach the window, so they are always handled */
    class InterceptedKeyEventArgs final
        : public rt::Object<InterceptedKeyEventArgs, wuc::IKeyEventArgs, wuc::ICoreWindowEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.KeyEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        InterceptedKeyEventArgs(
            _In_ const wuc::CorePhysicalKeyStatus &Status,
            _In_ ws::VirtualKey Key) noexcept : m_Status(Status), m_Key(Key)
        {
        }

        STDMETHODIMP
        get_VirtualKey(
            ws::VirtualKey *Value) override
        {
            *Value = m_Key;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            wuc::CorePhysicalKeyStatus *Value) override
        {
            *Value = m_Status;
            return S_OK;
        }

        STDMETHODIMP
        get_Handled(
            boolean *Value) override
        {
            *Value = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            boolean Value) override
        {
            if (Value)
                return S_OK;
            RoOriginateErrorW(E_ILLEGAL_STATE_CHANGE, 0, HandledMessage);
            return E_ILLEGAL_STATE_CHANGE;
        }

    private:
        const wuc::CorePhysicalKeyStatus m_Status;
        const ws::VirtualKey m_Key;
    };

    class KeyboardDeliveryInterceptor final
        : public rt::Object<KeyboardDeliveryInterceptor, cwabi::IKeyboardDeliveryInterceptor, cwabi::IRawInputEventHandler>,
          public CwKeyInterceptSink
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.KeyboardDeliveryInterceptor"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        explicit KeyboardDeliveryInterceptor(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        /* IKeyboardDeliveryInterceptor */
        STDMETHODIMP
        get_IsInterceptionEnabledWhenInForeground(
            boolean *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            *Value = m_Enabled;
            return S_OK;
        }

        /* The system decides whether the app may see keys meant for other windows */
        STDMETHODIMP
        put_IsInterceptionEnabledWhenInForeground(
            boolean Value) override
        {
            const bool Enable = Value != FALSE;
            bool Allowed = false;

            {
                std::scoped_lock Lock(m_Lock);
                if (Enable == m_Enabled)
                    return S_OK;

                HMODULE User32 = GetModuleHandleW(L"user32.dll");
                auto Intercept = User32 ? (PFN_KEYBOARD_INTERCEPT)GetProcAddress(User32, "EnableModernAppWindowKeyboardIntercept") : nullptr;
                if (Intercept)
                {
                    if (Intercept(m_Window, Enable))
                    {
                        Allowed = true;
                    }
                    else
                    {
                        const DWORD Error = GetLastError();
                        if (Error != ERROR_INVALID_ACCESS)
                            return HRESULT_FROM_WIN32(Error ? Error : ERROR_ASSERTION_FAILURE);
                    }
                }

                if (!Allowed)
                {
                    RoOriginateErrorW(E_ACCESSDENIED, 0, AccessMessage);
                    return E_ACCESSDENIED;
                }
                m_Enabled = Enable;
            }

            if (!Enable)
            {
                CwSetKeyInterceptSink(m_Window, nullptr);
                return S_OK;
            }
            return CwSetKeyInterceptSink(m_Window, this);
        }

        STDMETHODIMP
        add_KeyDown(
            cwabi::IInterceptedKeyHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_KeyDown.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_KeyDown(
            EventRegistrationToken Token) override
        {
            return m_KeyDown.Remove(Token);
        }

        STDMETHODIMP
        add_KeyUp(
            cwabi::IInterceptedKeyHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_KeyUp.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_KeyUp(
            EventRegistrationToken Token) override
        {
            return m_KeyUp.Remove(Token);
        }

        /* IRawInputEventHandler: a released key goes to KeyUp, anything else to KeyDown */
        STDMETHODIMP
        OnRawKeyboardInput(
            const wuc::CorePhysicalKeyStatus &Status,
            ws::VirtualKey Key) override
        {
            rt::ComPtr<InterceptedKeyEventArgs> Args = rt::Make<InterceptedKeyEventArgs>(Status, Key);
            if (!Args)
                return E_OUTOFMEMORY;

            auto &Target = Status.IsKeyReleased ? m_KeyUp : m_KeyDown;
            Target.Invoke(static_cast<cwabi::IKeyboardDeliveryInterceptor *>(this), static_cast<wuc::IKeyEventArgs *>(Args.Get()));
            return S_OK;
        }

        /* CwKeyInterceptSink: the window's raw input handler while interception is on */
        HRESULT
        OnRawKey(
            const wuc::CorePhysicalKeyStatus &Status,
            ws::VirtualKey Key) noexcept override
        {
            return OnRawKeyboardInput(Status, Key);
        }

        /* CwKeyInterceptSink: every key message of the window is taken while interception is on */
        bool
        OnInterceptedKey(
            UINT Message,
            WPARAM VirtualKey,
            LPARAM KeyData) noexcept override
        {
            wuc::CorePhysicalKeyStatus Status = {};

            UNREFERENCED_PARAMETER(Message);
            Status.RepeatCount = LOWORD(KeyData);
            Status.ScanCode = HIWORD(KeyData) & 0xFF;
            Status.IsExtendedKey = (HIWORD(KeyData) & KF_EXTENDED) != 0;
            Status.IsMenuKeyDown = (HIWORD(KeyData) & KF_ALTDOWN) != 0;
            Status.WasKeyDown = (HIWORD(KeyData) & KF_REPEAT) != 0;
            Status.IsKeyReleased = (HIWORD(KeyData) & KF_UP) != 0;
            OnRawKeyboardInput(Status, (ws::VirtualKey)VirtualKey);
            return true;
        }

    private:
        const HWND m_Window;
        std::mutex m_Lock;
        bool m_Enabled = false;
        rt::EventSource<cwabi::IInterceptedKeyHandler> m_KeyUp;
        rt::EventSource<cwabi::IInterceptedKeyHandler> m_KeyDown;
    };

    HRESULT
    MakeInterceptor(
        _In_ HWND Window,
        _Outptr_ IInspectable **Result)
    {
        return rt::MakeAs<IInspectable>(new (std::nothrow) KeyboardDeliveryInterceptor(Window), Result);
    }

    class KeyboardDeliveryInterceptorStatics final
        : public rt::ActivationFactory<KeyboardDeliveryInterceptorStatics, cwabi::IKeyboardDeliveryInterceptorStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.KeyboardDeliveryInterceptor"; }

        /* One interceptor per CoreWindow, kept by the window */
        STDMETHODIMP
        GetForCurrentView(
            cwabi::IKeyboardDeliveryInterceptor **Result) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<IInspectable> Attached;

            *Result = nullptr;
            CwGetWindowForThread(Window.Put());
            if (!Window)
            {
                RoOriginateErrorW(HRESULT_FROM_WIN32(ERROR_WINDOW_OF_OTHER_THREAD), 0, UiThreadMessage);
                return HRESULT_FROM_WIN32(ERROR_WINDOW_OF_OTHER_THREAD);
            }

            const HRESULT Status = CwWindowAttachment(Window.Get(), CwAttachKeyboardInterceptor, MakeInterceptor, Attached.Put());
            if (FAILED(Status))
                return Status;
            return Attached->QueryInterface(__uuidof(cwabi::IKeyboardDeliveryInterceptor), (void **)Result);
        }
    };
}

HRESULT
CwCreateKeyboardDeliveryInterceptorFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<KeyboardDeliveryInterceptorStatics>(Factory);
}
