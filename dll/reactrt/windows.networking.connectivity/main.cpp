/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Activation entry points of Windows.Networking.Connectivity.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"

namespace
{
    /* ConnectionSession, ConnectivityManager, CellularApnContext, RoutePolicy and the private classes are not provided yet */
    const rt::ClassEntry NcClasses[] = {
        { L"Windows.Networking.Connectivity.ConnectionProfileFilter", NcCreateFilterFactory },
        { L"Windows.Networking.Connectivity.NetworkInformation", NcCreateInformationFactory },
    };
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Module,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Module);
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
    return rt::GetActivationFactory(NcClasses, ClassId, Factory);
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

/* The status watch runs thread pool work in this module until it has fully stopped */
extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    if (NcStatusWatchActive())
        return S_FALSE;
    return rt::CanUnloadNow();
}
