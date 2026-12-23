/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared declarations of the InputHost runtime classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>

namespace wf = ABI::Windows::Foundation;

/* Windows.UI.Internal.Input.InputSite and WindowsMessageDelivery, in inputsite.cpp */
HRESULT IhCreateInputSiteStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateMessageDeliveryStatics(_Outptr_ IActivationFactory **Factory) noexcept;
void IhReleaseWindowClass() noexcept;

/* The input objects attached to an input site, in inputobjects.cpp */
HRESULT IhCreateKeyboardInputStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateFocusControllerStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateCursorControllerStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateMouseCaptureStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateTouchHitTestingStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateFocusObserverStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreatePointerObserverStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateDropTargetStatics(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT IhCreateActivationListenerStatics(_Outptr_ IActivationFactory **Factory) noexcept;
