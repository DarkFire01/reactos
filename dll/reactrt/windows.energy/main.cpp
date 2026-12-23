/*
 * PROJECT:     ReactOS Windows Energy Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.Energy.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "energy.hpp"

namespace
{
    HINSTANCE Instance;

    /* Battery, BatteryReport, PowerGridForecast and the internal power classes are not provided yet */
    const rt::ClassEntry EnClasses[] = {
        { L"Windows.System.Display.DisplayRequest", EnCreateDisplayRequestFactory },
        { L"Windows.System.Power.PowerManager", EnCreatePowerManagerFactory },
    };
}

HINSTANCE
EnInstance(VOID) noexcept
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
    return rt::GetActivationFactory(EnClasses, ClassId, Factory);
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
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Iid);

    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    if (EnPowerPolling())
        return S_FALSE;
    return rt::CanUnloadNow();
}
