/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme II (bnx2) family, not brought up yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdbcm.h"

/*
 * Windows drives BCM5706/5708/5709/5716 here after loading MIPS and RV2P
 * firmware into the chip. Until that firmware is available the device is
 * refused the way an unknown device is.
 */

static
VOID
NTAPI
Bnx2ResetState(VOID)
{
}

static
BOOLEAN
NTAPI
Bnx2IsSupported(VOID)
{
    return FALSE;
}

const BCM_FAMILY Bnx2Family =
{
    Bnx2ResetState,
    Bnx2IsSupported
};
