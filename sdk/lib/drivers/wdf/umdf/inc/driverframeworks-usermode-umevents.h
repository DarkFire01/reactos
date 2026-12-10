/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Manifest event provider stubs, ETW is not wired up yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <evntprov.h>

#define EventRegisterMicrosoft_Windows_DriverFrameworks_UserMode() ((void)0)
#define EventUnregisterMicrosoft_Windows_DriverFrameworks_UserMode() ((void)0)

/* Hardware access and loader events */
#define EventWriteEVENT_UMDF_FX_WRITE_TO_HARDWARE_START(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_WRITE_TO_HARDWARE_END(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_READ_FROM_HARDWARE_START(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_READ_FROM_HARDWARE_END(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_DDI_WRITE_TO_HARDWARE_START(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_DDI_WRITE_TO_HARDWARE_END(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_DDI_READ_FROM_HARDWARE_START(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_DDI_READ_FROM_HARDWARE_END(...) ((void)0)
#define EventWriteEVENT_UMDF_FX_INTERRUPT_NOTIFICATION_RECEIVED(...) ((void)0)
#define EventWriteEVENT_UMDF_DRIVER_DDI_TABLE_MISMATCH(...) ((void)0)

/* Performance provider, the handle stays zero until it is registered */
#define Microsoft_Windows_DriverFrameworks_UserMode_PerformanceHandle ((REGHANDLE)0)
#define EventRegisterMicrosoft_Windows_DriverFrameworks_UserMode_Performance() ((void)0)
#define EventUnregisterMicrosoft_Windows_DriverFrameworks_UserMode_Performance() ((void)0)

/* Id, Version, Channel, Level, Opcode, Task, Keyword */
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_REQUEST_START = {0x01, 0, 0, 0, 1, 1, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_REQUEST_COMPLETE = {0x02, 0, 0, 0, 2, 1, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_D0_ENTRY_START = {0x03, 0, 0, 0, 1, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_D0_ENTRY_STOP = {0x04, 0, 0, 0, 2, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_D0_EXIT_START = {0x05, 0, 0, 0, 1, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_D0_EXIT_STOP = {0x06, 0, 0, 0, 2, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_HW_PREPARE_START = {0x07, 0, 0, 0, 1, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_HW_PREPARE_STOP = {0x08, 0, 0, 0, 2, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_HW_RELEASE_START = {0x09, 0, 0, 0, 1, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_POWER_HW_RELEASE_STOP = {0x0a, 0, 0, 0, 2, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_EVTIOSTOP_START = {0x0b, 0, 0, 0, 1, 2, 0};
EXTERN_C __declspec(selectany) const EVENT_DESCRIPTOR FX_EVTIOSTOP_STOP = {0x0c, 0, 0, 0, 2, 2, 0};
