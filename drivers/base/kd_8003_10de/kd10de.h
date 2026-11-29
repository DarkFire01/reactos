/*
 * PROJECT:     ReactOS MediaTek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Definitions of the MediaTek USB device network debug transport
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* The USB function and its bounce rings come from kd_8003_5143, built for MTU3 */
#include <kd5143.h>

/* uart.c */
NTSTATUS
NTAPI
Kd10deSerialOutputInit(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _Out_opt_ PPHYSICAL_ADDRESS Address);

VOID
NTAPI
Kd10deSerialOutputByte(
    _In_ UCHAR Byte);
