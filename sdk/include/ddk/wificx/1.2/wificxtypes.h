/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFiCx handle types and driver globals
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

DECLARE_HANDLE(WIFIREQUEST);
DECLARE_HANDLE(WIFIDIRECTDEVICE);
DECLARE_HANDLE(WIFIPOWEROFFLOAD);
DECLARE_HANDLE(WIFIWAKESOURCE);

/* Opaque to clients, owned by the class extension */
struct _WIFIDIRECT_DEVICE_INIT;
typedef struct _WIFIDIRECT_DEVICE_INIT WIFIDIRECT_DEVICE_INIT;

typedef struct _WIFI_DRIVER_GLOBALS
{
    ULONG Unused;
} WIFI_DRIVER_GLOBALS, *PWIFI_DRIVER_GLOBALS;

typedef VOID (*WIFIFUNC)(VOID);

extern WIFIFUNC WifiFunctions[];

#ifdef __cplusplus
}
#endif
