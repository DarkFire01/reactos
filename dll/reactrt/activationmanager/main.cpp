/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     COM entry points of activationmanager.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "activationmanager.hpp"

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
    if (IsEqualCLSID(Clsid, CLSID_ApplicationActivationManager))
        return AmManagerClassFactory()->QueryInterface(Iid, Object);
    if (IsEqualCLSID(Clsid, CLSID_ActivationBrokerManager))
        return AmBrokerManagerClassFactory()->QueryInterface(Iid, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}
