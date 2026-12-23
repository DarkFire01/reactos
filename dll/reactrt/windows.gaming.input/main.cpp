/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.Gaming.Input.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"

namespace
{
    HINSTANCE Instance;

    /* The two ...EffectFactory names Windows registers have no factory behind them, there or here */
    const rt::ClassEntry GiClasses[] = {
        { L"Windows.Gaming.Input.ArcadeStick", GiCreateArcadeStickFactory },
        { L"Windows.Gaming.Input.Custom.GameControllerFactoryManager", GiCreateFactoryManagerFactory },
        { L"Windows.Gaming.Input.FlightStick", GiCreateFlightStickFactory },
        { L"Windows.Gaming.Input.ForceFeedback.ConditionForceEffect", GiCreateConditionForceEffectFactory },
        { L"Windows.Gaming.Input.ForceFeedback.ConstantForceEffect", GiCreateConstantForceEffectFactory },
        { L"Windows.Gaming.Input.ForceFeedback.PeriodicForceEffect", GiCreatePeriodicForceEffectFactory },
        { L"Windows.Gaming.Input.ForceFeedback.RampForceEffect", GiCreateRampForceEffectFactory },
        { L"Windows.Gaming.Input.Gamepad", GiCreateGamepadFactory },
        { L"Windows.Gaming.Input.Preview.GameControllerProviderInfo", GiCreateProviderInfoFactory },
        { L"Windows.Gaming.Input.Preview.LegacyGipGameControllerProvider", GiCreateLegacyGipFactory },
        { L"Windows.Gaming.Input.RacingWheel", GiCreateRacingWheelFactory },
        { L"Windows.Gaming.Input.RawGameController", GiCreateRawGameControllerFactory },
        { L"Windows.Gaming.Input.UINavigationController", GiCreateUINavigationControllerFactory },
    };
}

HINSTANCE
GiInstance(VOID) noexcept
{
    return Instance;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Module,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        Instance = Module;
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(GiClasses, ClassId, Factory);
}

/* The device watcher runs for the life of the process once started */
extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    if (GiDevicesStarted())
        return S_FALSE;
    return rt::CanUnloadNow();
}
