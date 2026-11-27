/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFiCx wake source objects
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _WIFI_WAKE_SOURCE_TYPE
{
    WifiWakeSourceTypeNloDiscovery = 1,
    WifiWakeSourceTypeApAssociationLost,
    WifiWakeSourceTypeGtkHandshakeError,
    WifiWakeSourceTypeFourWayHandshakeRequest,
    WifiWakeSourceTypeIncomingActionFrame,
    WifiWakeSourceTypeClientDriverDiagnostic,
} WIFI_WAKE_SOURCE_TYPE;

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
WIFI_WAKE_SOURCE_TYPE
(NTAPI *PFN_WIFIWAKESOURCEGETTYPE)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WIFIWAKESOURCE WakeSource);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
WIFI_WAKE_SOURCE_TYPE
WifiWakeSourceGetType(
    _In_ WIFIWAKESOURCE WakeSource)
{
    return ((PFN_WIFIWAKESOURCEGETTYPE)WifiFunctions[WifiWakeSourceGetTypeTableIndex])(
        WifiDriverGlobals, WakeSource);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
(NTAPI *PFN_WIFIWAKESOURCEGETADAPTER)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WIFIWAKESOURCE WakeSource);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NETADAPTER
WifiWakeSourceGetAdapter(
    _In_ WIFIWAKESOURCE WakeSource)
{
    return ((PFN_WIFIWAKESOURCEGETADAPTER)WifiFunctions[WifiWakeSourceGetAdapterTableIndex])(
        WifiDriverGlobals, WakeSource);
}

#ifdef __cplusplus
}
#endif
