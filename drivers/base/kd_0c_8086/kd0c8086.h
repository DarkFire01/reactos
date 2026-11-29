/*
 * PROJECT:     ReactOS Intel PCH USB KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Definitions of the Intel PCH USB device network debug transport
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* The USB function and the Synopsys controller come from kd_8003_5143, built for the PCH */
#include <kd5143.h>

/* uart.c */
NTSTATUS
NTAPI
Kd0c8086SerialOutputInit(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _Out_opt_ PPHYSICAL_ADDRESS Address);

VOID
NTAPI
Kd0c8086SerialOutputByte(
    _In_ UCHAR Byte);
