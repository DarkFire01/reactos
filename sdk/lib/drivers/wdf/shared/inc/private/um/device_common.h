/*++

Copyright (c) Microsoft. All rights reserved.

Module Name:

    device_common.h

Abstract:

    This file contains common types for device objects that are used in
    all three components (Wudfx, Wudfhost, WudfRd).

Author:



Revision History:



--*/

#pragma once

/* STACK_DEVICE_CAPABILITIES is in wudfmessage.h, shared with the host and the reflector */

#define ERROR_STRING_HW_ACCESS_NOT_ALLOWED                          \
        "Hardware access not allowed. Set the INF directive "       \
        "UmdfDirectHardwareAccess to AllowDirectHardwareAccess "    \
        "in driver's INF file to enable direct hardware access"

#define WUDF_POWER_POLICY_SETTINGS L"WudfPowerPolicySettings"

