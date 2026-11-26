/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Network device WMI events of the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* {57a60f36-7b95-4799-9efb-d169e6ea0397} */
DEFINE_GUID(GUID_NETCX_DEVICE_POWER_STATE_CHANGE,
    0x57a60f36, 0x7b95, 0x4799, 0x9e, 0xfb, 0xd1, 0x69, 0xe6, 0xea, 0x03, 0x97);

/* Data block of the device power transition event */
typedef struct _NETCX_DEVICE_POWER_STATE_CHANGE
{
    DEVICE_POWER_STATE TargetState;
    POWER_ACTION PowerAction;
} NETCX_DEVICE_POWER_STATE_CHANGE;

/* Set in NDIS_GUID Flags while a WMI client listens to the event */
#define NX_GUID_EVENT_ENABLED 0x80000000
