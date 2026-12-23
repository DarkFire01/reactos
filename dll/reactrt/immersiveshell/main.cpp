/*
 * PROJECT:     ReactOS Immersive Shell Service Provider
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     COM entry points of windows.immersiveshell.serviceprovider.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "serviceprovider.hpp"

/* Exported for debugger triage of the shell; nothing in the module writes it yet */
extern "C" ULONG_PTR g_immersiveShellTriageBlock[4] = { 0 };

namespace
{
    ish::ClassFactory ControllerFactory(CreateShellController);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}

extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    if (IsEqualCLSID(Clsid, CLSID_ImmersiveShellControllerObject))
        return ControllerFactory.QueryInterface(Iid, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}
