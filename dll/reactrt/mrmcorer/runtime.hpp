/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Runtime side of MrmCoreR.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "mrmcorer.hpp"

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.ui.h>
#include <windows.ui.core.h>
#include <windows.applicationmodel.resources.h>
#include <windows.applicationmodel.resources.core.h>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/collections.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wuc = ABI::Windows::UI::Core;
namespace ar = ABI::Windows::ApplicationModel::Resources;
namespace arc = ABI::Windows::ApplicationModel::Resources::Core;

/* Makes a Windows.Foundation.Uri */
HRESULT
MrmCreateUri(
    _In_ std::wstring_view Text,
    _Outptr_ wf::IUriRuntimeClass **Uri);

/* The text of a Uri as it was given */
HRESULT
MrmUriText(
    _In_ wf::IUriRuntimeClass *Uri,
    _Out_ std::wstring &Text);

/* A ResourceContext holding Context */
HRESULT
MrmCreateContext(
    _In_ const MRM_CONTEXT &Context,
    _Outptr_ arc::IResourceContext **Created);

/* The values of a ResourceContext; null takes the process default */
HRESULT
MrmReadContext(
    _In_opt_ arc::IResourceContext *Source,
    _Out_ MRM_CONTEXT &Context);
