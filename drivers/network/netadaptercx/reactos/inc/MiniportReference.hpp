/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reference on an NDIS miniport handle
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wil/resource.h>

/* Owns one NdisWdfMiniportTryReference reference */
using unique_miniport_reference = wil::unique_any<NDIS_HANDLE, decltype(&::NdisWdfMiniportDereference), &::NdisWdfMiniportDereference>;
