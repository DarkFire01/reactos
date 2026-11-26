/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Class extension WDF interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/*
 * The tree's wdfcxbase.h carries the class extension inline helpers too, so
 * the copies in wdfcx.h are skipped to keep one definition of each.
 */
#ifndef FX_CORE_MODE
#define NETCX_FX_CORE_MODE_SET
#define FX_CORE_MODE
#endif

#include "../../../../../sdk/lib/drivers/wdf/wdfcx.h"

#ifdef NETCX_FX_CORE_MODE_SET
#undef FX_CORE_MODE
#undef NETCX_FX_CORE_MODE_SET
#endif

#include "../../../../../sdk/lib/drivers/wdf/wdfcxbase.h"
