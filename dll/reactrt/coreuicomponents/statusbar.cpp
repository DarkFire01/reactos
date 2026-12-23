/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement.StatusBar and SystemTray, which only phone shells provide
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

namespace
{
    typedef VOID (NTAPI *CUI_GET_DEVICE_FAMILY)(PULONGLONG UapInfo, PULONG DeviceFamily, PULONG DeviceForm);

    /* Device family of the running system, desktop when ntdll cannot tell */
    ULONG
    CuiDeviceFamily()
    {
        static CUI_GET_DEVICE_FAMILY Query =
            reinterpret_cast<CUI_GET_DEVICE_FAMILY>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetDeviceFamilyInfoEnum"));
        ULONG Family = DEVICEFAMILYINFOENUM_DESKTOP;

        if (Query)
            Query(nullptr, &Family, nullptr);
        return Family;
    }

    class CuiStatusBarFactory final : public rt::ActivationFactory<CuiStatusBarFactory, wuv::IStatusBarStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.StatusBar"; }

        /* Only the phone families of the core OS have a status bar; elsewhere the class is not there */
        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wuv::IStatusBar **StatusBar) override
        {
            const ULONG Family = CuiDeviceFamily();

            if (Family != DEVICEFAMILYINFOENUM_8828080 && Family != DEVICEFAMILYINFOENUM_WINDOWS_CORE)
                return REGDB_E_CLASSNOTREG;

            if (StatusBar)
                *StatusBar = nullptr;
            return E_NOTIMPL;
        }
    };

    class CuiSystemTrayFactory final : public rt::ActivationFactory<CuiSystemTrayFactory, wuv::ISystemTrayStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.SystemTray"; }

        /* The tray hangs off the phone CoreWindow; a desktop CoreWindow refuses that interface */
        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wuv::ISystemTray **SystemTray) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<ICuiPhoneCoreWindow> Phone;
            HWND WindowHandle;

            if (!SystemTray)
                return E_INVALIDARG;

            HRESULT Status = CuiGetThreadCoreWindow(Window.Put(), &WindowHandle);
            if (FAILED(Status))
                return Status;

            Status = Window->QueryInterface(__uuidof(ICuiPhoneCoreWindow), Phone.PutVoid());
            if (FAILED(Status))
                return Status;

            *SystemTray = nullptr;
            return E_NOTIMPL;
        }
    };
}

HRESULT
CuiCreateStatusBarFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiStatusBarFactory>(Factory);
}

HRESULT
CuiCreateSystemTrayFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiSystemTrayFactory>(Factory);
}
