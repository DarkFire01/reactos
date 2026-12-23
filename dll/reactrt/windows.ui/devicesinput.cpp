/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Devices.Input capabilities and MouseDevice
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

#ifndef SM_MAXIMUMTOUCHES
#define SM_MAXIMUMTOUCHES 95
#endif

/* Devices sending absolute positions MouseDevice keeps track of at once */
#define DI_TRACKED_DEVICES 8

namespace
{
    class KeyboardCapabilities final : public rt::Object<KeyboardCapabilities, cwabi::IKeyboardCapabilities>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.KeyboardCapabilities"; }

        /* Any keyboard among the raw input devices counts */
        STDMETHODIMP
        get_KeyboardPresent(
            INT32 *Value) override
        {
            std::vector<RAWINPUTDEVICELIST> Devices;
            UINT Count = 10;

            *Value = 0;
            for (;;)
            {
                try
                {
                    Devices.resize(Count);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }

                const UINT Returned = GetRawInputDeviceList(Devices.data(), &Count, sizeof(Devices[0]));
                if (Returned != (UINT)-1)
                {
                    Devices.resize(Returned);
                    break;
                }
                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                    return HRESULT_FROM_WIN32(GetLastError());
            }

            for (const RAWINPUTDEVICELIST &Device : Devices)
            {
                if (Device.dwType == RIM_TYPEKEYBOARD)
                {
                    *Value = 1;
                    break;
                }
            }
            return S_OK;
        }
    };

    class MouseCapabilities final : public rt::Object<MouseCapabilities, cwabi::IMouseCapabilities>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.MouseCapabilities"; }

        STDMETHODIMP
        get_MousePresent(
            INT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_MOUSEPRESENT) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_VerticalWheelPresent(
            INT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_MOUSEWHEELPRESENT) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_HorizontalWheelPresent(
            INT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_MOUSEHORIZONTALWHEELPRESENT) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_SwapButtons(
            INT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_SWAPBUTTON) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_NumberOfButtons(
            UINT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_CMOUSEBUTTONS);
            return S_OK;
        }
    };

    class TouchCapabilities final : public rt::Object<TouchCapabilities, cwabi::ITouchCapabilities>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.TouchCapabilities"; }

        STDMETHODIMP
        get_TouchPresent(
            INT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_MAXIMUMTOUCHES) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_Contacts(
            UINT32 *Value) override
        {
            *Value = GetSystemMetrics(SM_MAXIMUMTOUCHES);
            return S_OK;
        }
    };

    template <class Object>
    class SimpleFactory final : public rt::ActivationFactory<SimpleFactory<Object>>
    {
    public:
        static const wchar_t *ClassName() { return Object::ClassName(); }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) Object(), Instance);
        }
    };

    class MouseEventArgs final : public rt::Object<MouseEventArgs, cwabi::IMouseEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.MouseEventArgs"; }

        explicit MouseEventArgs(
            const cwabi::CW_MOUSE_DELTA &Delta) noexcept : m_Delta(Delta)
        {
        }

        STDMETHODIMP
        get_MouseDelta(
            cwabi::CW_MOUSE_DELTA *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Delta;
            return S_OK;
        }

    private:
        const cwabi::CW_MOUSE_DELTA m_Delta;
    };

    /* A device that reports absolute positions and the last position it reported */
    struct TRACKED_DEVICE
    {
        HANDLE Device;
        LONG X;
        LONG Y;
    };

    /*
     * Relative mouse motion of the view's window, read from raw input while anyone listens.
     * Events belong to the window's thread.
     */
    class MouseDevice final : public rt::Object<MouseDevice, cwabi::IMouseDevice>, public CwRawMouseSink
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.MouseDevice"; }
        static bool Agile() noexcept { return false; }

        explicit MouseDevice(
            _In_ HWND Window) noexcept : m_Window(Window), m_ThreadId(GetWindowThreadProcessId(Window, nullptr))
        {
        }

        STDMETHODIMP
        add_MouseMoved(
            cwabi::IMouseMovedHandler *Handler,
            EventRegistrationToken *Cookie) override
        {
            if (GetCurrentThreadId() != m_ThreadId)
                return Fail(RPC_E_WRONG_THREAD);
            if (!Handler)
                return E_INVALIDARG;

            const HRESULT Status = m_Moved.Add(Handler, Cookie);
            if (SUCCEEDED(Status))
                UpdateListening();
            return Status;
        }

        STDMETHODIMP
        remove_MouseMoved(
            EventRegistrationToken Cookie) override
        {
            if (GetCurrentThreadId() != m_ThreadId)
                return Fail(RPC_E_WRONG_THREAD);

            const HRESULT Status = m_Moved.Remove(Cookie);
            if (SUCCEEDED(Status))
                UpdateListening();
            return Status;
        }

        void
        OnRawMouse(
            HANDLE Device,
            const RAWMOUSE &Input) noexcept override
        {
            cwabi::CW_MOUSE_DELTA Delta = { Input.lLastX, Input.lLastY };

            if (!(Input.usFlags & MOUSE_MOVE_ABSOLUTE))
                ForgetDevice(Device);
            else if (!AbsoluteToDelta(Device, Delta))
                return;

            rt::ComPtr<cwabi::IMouseEventArgs> Args;
            if (SUCCEEDED(rt::MakeAs<cwabi::IMouseEventArgs>(new (std::nothrow) MouseEventArgs(Delta), Args.Put())))
                m_Moved.Invoke(static_cast<cwabi::IMouseDevice *>(this), Args.Get());
        }

    private:
        static
        HRESULT
        Fail(
            _In_ HRESULT Error)
        {
            RoOriginateError(Error, nullptr);
            return Error;
        }

        void
        UpdateListening(VOID)
        {
            const bool Wanted = !m_Moved.Empty();

            if (Wanted == m_Listening)
                return;
            if (SUCCEEDED(CwSetRawMouseSink(m_Window, Wanted ? this : nullptr)))
                m_Listening = Wanted;
            if (!Wanted)
                ZeroMemory(m_Tracked, sizeof(m_Tracked));
        }

        /* A device that moves relatively drops out of the table, keeping the used slots together */
        void
        ForgetDevice(
            _In_ HANDLE Device)
        {
            const HANDLE Key = Device ? Device : INVALID_HANDLE_VALUE;
            ULONG Used = 0;
            ULONG Found = DI_TRACKED_DEVICES;

            while (Used < DI_TRACKED_DEVICES && m_Tracked[Used].Device)
            {
                if (m_Tracked[Used].Device == Key)
                    Found = Used;
                Used++;
            }
            if (Found == DI_TRACKED_DEVICES)
                return;
            m_Tracked[Found] = m_Tracked[Used - 1];
            ZeroMemory(&m_Tracked[Used - 1], sizeof(m_Tracked[Used - 1]));
        }

        /*
         * Turns an absolute position into motion since the device's previous one. The first
         * position of a device only starts tracking it and yields no motion.
         */
        bool
        AbsoluteToDelta(
            _In_ HANDLE Device,
            _Inout_ cwabi::CW_MOUSE_DELTA &Delta)
        {
            HANDLE Key = Device ? Device : INVALID_HANDLE_VALUE;

            for (TRACKED_DEVICE &Slot : m_Tracked)
            {
                if (Slot.Device == Key)
                {
                    const LONG X = Delta.X, Y = Delta.Y;
                    Delta.X = X - Slot.X;
                    Delta.Y = Y - Slot.Y;
                    Slot.X = X;
                    Slot.Y = Y;
                    return true;
                }
                if (!Slot.Device)
                {
                    Slot = { Key, Delta.X, Delta.Y };
                    return false;
                }
            }
            return false;
        }

        const HWND m_Window;
        const DWORD m_ThreadId;
        bool m_Listening = false;
        TRACKED_DEVICE m_Tracked[DI_TRACKED_DEVICES] = {};
        rt::EventSource<cwabi::IMouseMovedHandler> m_Moved{ rt::EventWrap::Direct };
    };

    HRESULT
    MakeMouseDevice(
        _In_ HWND Window,
        _Outptr_ IInspectable **Result)
    {
        return rt::MakeAs<IInspectable>(new (std::nothrow) MouseDevice(Window), Result);
    }

    class MouseDeviceStatics final : public rt::ActivationFactory<MouseDeviceStatics, cwabi::IMouseDeviceStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.MouseDevice"; }

        /* The one MouseDevice of the calling thread's CoreWindow */
        STDMETHODIMP
        GetForCurrentView(
            cwabi::IMouseDevice **Device) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<IInspectable> Attached;

            *Device = nullptr;
            CwGetWindowForThread(Window.Put());
            if (!Window)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

            const HRESULT Status = CwWindowAttachment(Window.Get(), CwAttachMouseDevice, MakeMouseDevice, Attached.Put());
            if (FAILED(Status))
                return Status;
            return Attached->QueryInterface(__uuidof(cwabi::IMouseDevice), reinterpret_cast<void **>(Device));
        }
    };
}

HRESULT
CwCreateKeyboardCapabilitiesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SimpleFactory<KeyboardCapabilities>>(Factory);
}

HRESULT
CwCreateMouseCapabilitiesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SimpleFactory<MouseCapabilities>>(Factory);
}

HRESULT
CwCreateTouchCapabilitiesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SimpleFactory<TouchCapabilities>>(Factory);
}

HRESULT
CwCreateMouseDeviceFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MouseDeviceStatics>(Factory);
}
