/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IEEE 802.11 MAC header
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <pshpack1.h>

typedef struct _DOT11_FRAME_CTRL
{
    USHORT Version : 2;
    USHORT Type : 2;
    USHORT Subtype : 4;
    USHORT ToDS : 1;
    USHORT FromDS : 1;
    USHORT MoreFrag : 1;
    USHORT Retry : 1;
    USHORT PwrMgt : 1;
    USHORT MoreData : 1;
    USHORT WEP : 1;
    USHORT Order : 1;
} DOT11_FRAME_CTRL, *PDOT11_FRAME_CTRL;

typedef UCHAR DOT11_MAC_ADDRESS_BYTES[6];

typedef struct _DOT11_MAC_HEADER
{
    DOT11_FRAME_CTRL FrameControl;
    USHORT DurationID;
    DOT11_MAC_ADDRESS_BYTES Address1;
    DOT11_MAC_ADDRESS_BYTES Address2;
    DOT11_MAC_ADDRESS_BYTES Address3;
    USHORT SequenceControl;
} DOT11_MAC_HEADER, *PDOT11_MAC_HEADER;

#include <poppack.h>

C_ASSERT(sizeof(DOT11_MAC_HEADER) == 24);
