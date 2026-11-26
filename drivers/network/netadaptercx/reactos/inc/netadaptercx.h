/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Public NetAdapterCx interface as seen by the framework itself
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The framework includes the shared net headers on their own, so the build
 * keeps NETCX_ADAPTER_2 defined and drops it only around the public header.
 */

#pragma once

#undef NETCX_ADAPTER_2
#include "../../../../../sdk/include/ddk/netcx/kmdf/adapter/2.4/netadaptercx.h"
#define NETCX_ADAPTER_2
