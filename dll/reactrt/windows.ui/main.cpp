/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.UI.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

namespace
{
    const rt::ClassEntry UiClasses[] = {
        { L"Windows.Devices.Haptics.InputHapticsManager", CwCreateInputHapticsManagerFactory },
        { L"Windows.Devices.Haptics.KnownSimpleHapticsControllerWaveforms", CwCreateHapticWaveformsFactory },
        { L"Windows.Devices.Haptics.SimpleHapticsController", CwCreateSimpleHapticsControllerFactory },
        { L"Windows.Devices.Haptics.SimpleHapticsControllerFeedback", CwCreateSimpleHapticsControllerFeedbackFactory },
        { L"Windows.Devices.Input.KeyboardCapabilities", CwCreateKeyboardCapabilitiesFactory },
        { L"Windows.Devices.Input.MouseCapabilities", CwCreateMouseCapabilitiesFactory },
        { L"Windows.Devices.Input.MouseDevice", CwCreateMouseDeviceFactory },
        { L"Windows.Devices.Input.PointerDevice", CwCreatePointerDeviceFactory },
        { L"Windows.Devices.Input.TouchCapabilities", CwCreateTouchCapabilitiesFactory },
        { L"Windows.UI.Core.ComponentDisplayInformation", CwCreateComponentDisplayInformationFactory },
        { L"Windows.UI.Core.CoreCursor", CwCreateCoreCursorFactory },
        { L"Windows.UI.Core.CoreDispatcher", CwCreateCoreDispatcherFactory },
        { L"Windows.UI.Core.CoreWindow", CwCreateCoreWindowFactory },
        { L"Windows.UI.Core.CoreWindowResizeManager", CwCreateCoreWindowResizeManagerFactory },
        { L"Windows.UI.Core.InternalCoordinateConversionStatics", CwCreateCoordinateConversionFactory },
        { L"Windows.UI.Core.InternalUICoreStatics", CwCreateUICoreStaticsFactory },
        { L"Windows.UI.Core.Private.DesktopWindowContentBridge", CwCreateDesktopWindowContentBridgeFactory },
        { L"Windows.UI.Input.Core.RadialControllerIndependentInputSource", CwCreateRadialControllerIndependentInputSourceFactory },
        { L"Windows.UI.Input.GestureRecognizer", CwCreateGestureRecognizerFactory },
        { L"Windows.UI.Input.KeyboardDeliveryInterceptor", CwCreateKeyboardDeliveryInterceptorFactory },
        { L"Windows.UI.Input.PhysicalGestureRecognizer", CwCreatePhysicalGestureRecognizerFactory },
        { L"Windows.UI.Input.PointerPoint", CwCreatePointerPointFactory },
        { L"Windows.UI.Input.PointerVisualizationSettings", CwCreatePointerVisualizationSettingsFactory },
        { L"Windows.UI.Input.RadialController", CwCreateRadialControllerFactory },
        { L"Windows.UI.Internal.Input.InteractiveObjectDeviceManager", CwCreateInteractiveObjectDeviceManagerFactory },
        { L"Windows.UI.ViewManagement.AccessibilitySettings", CwCreateAccessibilitySettingsFactory },
        { L"Windows.UI.ViewManagement.ApplicationViewScaling", CwCreateApplicationViewScalingFactory },
        { L"Windows.UI.ViewManagement.UISettings", CwCreateUISettingsFactory },
    };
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
    UNREFERENCED_PARAMETER(Reserved);

    /* A thread's dispatcher lives as long as the thread */
    if (Reason == DLL_THREAD_DETACH)
        CwThreadDetach();
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(UiClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
WindowsUiProxyDllCanUnloadNow(VOID);

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    if (rt::CanUnloadNow() != S_OK)
        return S_FALSE;

    return WindowsUiProxyDllCanUnloadNow();
}
