/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of MrmCoreR.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "runtime.hpp"

namespace
{
    const rt::ClassEntry ResourceClasses[] = {
        { L"Windows.ApplicationModel.Resources.Core.ResourceContext", MrmCreateResourceContextFactory },
        { L"Windows.ApplicationModel.Resources.Core.ResourceManager", MrmCreateResourceManagerFactory },
        { L"Windows.ApplicationModel.Resources.ResourceLoader", MrmCreateResourceLoaderFactory },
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
    return rt::GetActivationFactory(ResourceClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
