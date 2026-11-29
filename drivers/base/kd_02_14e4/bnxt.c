/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme-C/E (bnxt) family, not brought up yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdbcm.h"

/* BCM573xx, 574xx, 575xx and 576xx, physical and virtual functions */
static const USHORT BnxtDeviceIds[] =
{
    0x1041, 0x1042, 0x1043, 0x1604, 0x1605, 0x1606, 0x1607, 0x1608,
    0x1609, 0x1614, 0x16BD, 0x16C0, 0x16C1, 0x16C5, 0x16C9, 0x16CA,
    0x16CC, 0x16CD, 0x16CE, 0x16CF, 0x16D0, 0x16D1, 0x16D2, 0x16D4,
    0x16D5, 0x16D6, 0x16D7, 0x16D8, 0x16D9, 0x16DA, 0x16DB, 0x16DC,
    0x16DE, 0x16DF, 0x16E0, 0x16E2, 0x16E3, 0x16E4, 0x16E7, 0x16E8,
    0x16E9, 0x16EA, 0x16EB, 0x16EC, 0x16ED, 0x16EE, 0x16EF, 0x16F0,
    0x16F1, 0x1750, 0x1751, 0x1752, 0x1760, 0x1761, 0x1762, 0x1799,
    0x1800, 0x1801, 0x1802, 0x1803, 0x1804, 0x1805, 0x1806, 0x1807,
    0x1808, 0x1809, 0x1812, 0x1902, 0x1903, 0x1906, 0x1907, 0x190A,
    0x190B, 0xD802, 0xD804, 0xD812, 0xD814, 0xD818, 0xD82A, 0xD82B,
    0xD82C, 0xD82D, 0xD82E, 0xD82F
};

BOOLEAN
NTAPI
BnxtIsDeviceId(
    _In_ USHORT DeviceId)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(BnxtDeviceIds); Index++)
    {
        if (BnxtDeviceIds[Index] == DeviceId)
            return TRUE;
    }

    return FALSE;
}

/*
 * Windows talks to the on chip firmware over the HWRM mailbox for these
 * parts. That path is not written yet, so the device is refused the way an
 * unknown device is.
 */

static
VOID
NTAPI
BnxtResetState(VOID)
{
}

static
BOOLEAN
NTAPI
BnxtIsSupported(VOID)
{
    return FALSE;
}

const BCM_FAMILY BnxtFamily =
{
    BnxtResetState,
    BnxtIsSupported
};
