/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of CoreUIComponents.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

namespace
{
    const rt::ClassEntry CuiClasses[] = {
        { L"Windows.Phone.UI.Core.CoreNavigationClient", CuiCreateCoreNavigationClientFactory },
        { L"Windows.Phone.UI.Core.ImmersiveNavigationClient", CuiCreateImmersiveNavigationClientFactory },
        { L"Windows.Phone.UI.Input.HardwareButtons", CuiCreateHardwareButtonsFactory },
        { L"Windows.UI.Core.Preview.SystemNavigationManagerPreview", CuiCreateNavigationPreviewFactory },
        { L"Windows.UI.Core.SystemNavigationManager", CuiCreateNavigationFactory },
        { L"Windows.UI.ViewManagement.StatusBar", CuiCreateStatusBarFactory },
        { L"Windows.UI.ViewManagement.SystemTray", CuiCreateSystemTrayFactory },
    };
}

HRESULT
CuiGetThreadCoreWindow(
    _Outptr_ wuc::ICoreWindow **Window,
    _Out_ HWND *WindowHandle)
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<wuc::ICoreWindow> Found;
    rt::ComPtr<ICoreWindowInterop> Interop;
    const rt::StringReference Name(L"Windows.UI.Core.CoreWindow");

    *Window = nullptr;
    *WindowHandle = nullptr;

    HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid());
    if (FAILED(Status))
        return Status;

    Status = Statics->GetForCurrentThread(Found.Put());
    if (FAILED(Status))
        return Status;

    /* Views only exist on threads that own a CoreWindow */
    if (!Found)
        return E_UNEXPECTED;

    Status = Found.As(Interop);
    if (FAILED(Status))
        return Status;

    Status = Interop->get_WindowHandle(WindowHandle);
    if (FAILED(Status))
        return Status;

    *Window = Found.Detach();
    return S_OK;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(CuiClasses, ClassId, Factory);
}

/* The module has no classic COM classes */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    if (IsEqualCLSID(ClassId, CLSID_CuiUapSplashScreenEvents))
        return CuiGetSplashScreenClassObject(Iid, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
