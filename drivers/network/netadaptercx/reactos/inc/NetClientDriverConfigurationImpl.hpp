/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registry tunables of the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <NetClientDriverConfigurationConstants.h>

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
DriverConfigurationInitialize(VOID);

_IRQL_requires_max_(DISPATCH_LEVEL)
ULONG
NetClientQueryDriverConfigurationUlong(
    _In_ DRIVER_CONFIG_ENUM ConfigurationEnum);

_IRQL_requires_max_(DISPATCH_LEVEL)
BOOLEAN
NetClientQueryDriverConfigurationBoolean(
    _In_ DRIVER_CONFIG_ENUM ConfigurationEnum);
