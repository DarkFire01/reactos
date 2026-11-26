/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registry tunables of the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

typedef enum DRIVER_CONFIG_ENUM
{
    ALLOW_DMA_HAL_BYPASS = 0,
    DMA_BOUNCE_POLICY = 1,
    IGNORE_VERIFIER_DEBUG_BREAK = 2,
} DRIVER_CONFIG_ENUM;

/* Value names under the driver Parameters and persistent state keys */
#define ALLOW_DMA_HAL_BYPASS_NAME L"AllowDmaHalBypass"
#define DMA_BOUNCE_POLICY_NAME L"DmaBouncePolicy"
#define IGNORE_VERIFIER_DEBUG_BREAK_NAME L"IgnoreVerifierDebugBreak"

#define DRIVER_CONFIG_KNOB_IS_BOOLEAN 0x1
