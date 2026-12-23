/*
 * PROJECT:     ReactOS Resource Manager Client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared declarations of rmclient.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>
/* roerrorapi.h has no C++ guard of its own */
extern "C" {
#include <roerrorapi.h>
}

#define NTOS_MODE_USER
extern "C"
{
#include <ndk/exfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
}

#include <windows.foundation.h>
#include <windows.system.memorymanager.h>

#include <span>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>

namespace wf = ABI::Windows::Foundation;
namespace ws = ABI::Windows::System;

HRESULT
RmCreateMemoryManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;
