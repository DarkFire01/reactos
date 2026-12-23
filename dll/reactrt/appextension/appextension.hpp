/*
 * PROJECT:     ReactOS App Extension Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of AppExtension.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.applicationmodel.appextensions.h>
#include <windows.ui.core.h>

#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>
#include <rt/string.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wame = ABI::Windows::ApplicationModel::AppExtensions;
namespace wuc = ABI::Windows::UI::Core;

HRESULT AeCreateCatalogFactory(_Outptr_ IActivationFactory **Factory) noexcept;
