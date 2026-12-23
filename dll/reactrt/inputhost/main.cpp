/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Activation entry points of inputhost.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "inputhost.hpp"

namespace
{
    const rt::ClassEntry IhClasses[] = {
        { L"Windows.UI.Internal.Input.InputSite", IhCreateInputSiteStatics },
        { L"Windows.UI.Internal.Input.WindowsMessageDelivery", IhCreateMessageDeliveryStatics },
        { L"Windows.UI.Internal.Input.KeyboardInput", IhCreateKeyboardInputStatics },
        { L"Windows.UI.Internal.Input.FocusController", IhCreateFocusControllerStatics },
        { L"Windows.UI.Internal.Input.PointerCursorController", IhCreateCursorControllerStatics },
        { L"Windows.UI.Internal.Input.MouseCapture", IhCreateMouseCaptureStatics },
        { L"Windows.UI.Internal.Input.TouchHitTestingProvider", IhCreateTouchHitTestingStatics },
        { L"Windows.UI.Internal.Input.FocusObserver", IhCreateFocusObserverStatics },
        { L"Windows.UI.Internal.Input.PointerInputObserver", IhCreatePointerObserverStatics },
        { L"Windows.UI.Internal.Input.InputDropTarget", IhCreateDropTargetStatics },
        { L"Windows.UI.Internal.Input.InputActivationListenerPartner", IhCreateActivationListenerStatics },
    };
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(IhClasses, ClassId, Factory);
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
    HRESULT Status = rt::CanUnloadNow();

    if (Status == S_OK)
        IhReleaseWindowClass();
    return Status;
}
