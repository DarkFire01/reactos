/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Class factory entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47langs.hpp"

/* No runtime or COM classes are served from this module */
extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ void **Factory)
{
    UNREFERENCED_PARAMETER(ClassId);

    if (!Factory)
        return E_POINTER;
    *Factory = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID InterfaceId,
    _Outptr_ void **Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(InterfaceId);

    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}
