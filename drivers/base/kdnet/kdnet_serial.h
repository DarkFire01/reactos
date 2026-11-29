/*
 * PROJECT:     ReactOS Networking Debugging Module
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET over a serial extensibility module
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* kdnet's frame buffers sit this far below the extension's context */
#define KDNET_SERIAL_AREA_SIZE  0xB000

extern BOOLEAN KdNetSerialMode;

NTSTATUS
KdNetSerialAttach(
    _Inout_ PKDNET_EXTENSIBILITY_EXPORTS Exports);

PVOID
KdNetSerialPrepareContext(
    _In_ PVOID Context,
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device);

VOID
NTAPI
KdNetStall(
    _In_ ULONG Microseconds);
