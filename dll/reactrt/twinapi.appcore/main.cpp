/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of twinapi.appcore.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

namespace
{
    const rt::ClassEntry AcClasses[] = {
        { L"Windows.ApplicationModel.Core.CoreApplication", AcCreateCoreApplicationFactory },
        { L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs", AcCreateLaunchArgsFactory },
        { L"Windows.UI.CustomMaterialProperties", AcCreateMaterialFactory },
        { L"Windows.UI.MaterialProperties", AcCreateMaterialDefaults },
        { L"Windows.UI.ViewManagement.ApplicationView", AcCreateApplicationViewFactory },
        { L"Windows.UI.ViewManagement.UIViewSettings", AcCreateUIViewSettingsFactory },
        { L"Windows.UI.ViewManagement.ViewModePreferences", AcCreateViewModePreferencesFactory },
        { L"Windows.UI.Input.RadialControllerMenu", AcCreateRadialMenuFactory },
        { L"Windows.UI.Input.RadialControllerMenuItem", AcCreateRadialMenuItemFactory },
        { L"Windows.UI.Input.RadialControllerConfiguration", AcCreateRadialConfigurationFactory },
        { L"Windows.System.Profile.AnalyticsInfo", AcCreateAnalyticsInfoFactory },
        { L"Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation", AcCreateEasClientDeviceInformationFactory },
        { L"Windows.System.UserProfile.AdvertisingManager", AcCreateAdvertisingManagerFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(AcClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
