/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.Graphics.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

namespace
{
    HINSTANCE Instance;

    const rt::ClassEntry GxClasses[] = {
        { L"Windows.Graphics.Display.DisplayInformation", GxCreateDisplayInformationFactory },
        { L"Windows.Graphics.Display.DisplayProperties", GxCreateDisplayPropertiesFactory },
        { L"Windows.Graphics.Display.DisplayServices", GxCreateDisplayServicesFactory },
    };
}

HINSTANCE
GxInstance(VOID) noexcept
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
    return rt::GetActivationFactory(GxClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
