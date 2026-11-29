/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme II 10G (bnx2x) family, not brought up yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdbcm.h"

/* 57710 through 57840, physical and virtual functions */
static const USHORT Bnx2xDeviceIds[] =
{
    0x163D, 0x163E, 0x164E, 0x164F, 0x1650, 0x1662, 0x1663, 0x168A,
    0x168D, 0x168E, 0x16A1, 0x16A2, 0x16A4, 0x16A5, 0x16AE
};

BOOLEAN
NTAPI
Bnx2xIsDeviceId(
    _In_ USHORT DeviceId)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Bnx2xDeviceIds); Index++)
    {
        if (Bnx2xDeviceIds[Index] == DeviceId)
            return TRUE;
    }

    return FALSE;
}

/*
 * Windows loads the storm processor firmware and the chip init tables for
 * these parts. Until those are available the device is refused the way an
 * unknown device is.
 */

static
VOID
NTAPI
Bnx2xResetState(VOID)
{
}

static
BOOLEAN
NTAPI
Bnx2xIsSupported(VOID)
{
    return FALSE;
}

const BCM_FAMILY Bnx2xFamily =
{
    Bnx2xResetState,
    Bnx2xIsSupported
};
