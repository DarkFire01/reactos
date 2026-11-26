/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetSetup registry locations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define NETSETUP_MAX_REGISTRY_PATH_CCH 256

#define NDIS_BIND_REGISTRY_CCS_KEY L"\\Registry\\Machine\\System\\CurrentControlSet"
#define NDIS_BIND_REGISTRY_CONTROL_KEY L"Control"
#define NDIS_BIND_REGISTRY_NETWORKSETUP_KEY L"NetworkSetup2"
#define NDIS_BIND_REGISTRY_INTERFACES_KEY L"Interfaces"
#define NDIS_BIND_REGISTRY_KERNEL_KEY L"Kernel"
