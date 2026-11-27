/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WiFiCx power offload objects
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _WIFI_POWER_OFFLOAD_TYPE
{
    WifiPowerOffloadType80211RsnRekey = 1,
    WifiPowerOffloadTypeWakeOnIncomingActionFrame
} WIFI_POWER_OFFLOAD_TYPE;

#define WIFI_RSN_MAX_CIPHER_KEY_LENGTH 32

typedef struct _WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS
{
    ULONG Size;
    ULONG ProtocolOffloadId;
    UINT64 ReplayCounter;
    ULONG KCKLength;
    ULONG KEKLength;
    UCHAR KCK[WIFI_RSN_MAX_CIPHER_KEY_LENGTH];
    UCHAR KEK[WIFI_RSN_MAX_CIPHER_KEY_LENGTH];
} WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS;

FORCEINLINE
VOID
WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS_INIT(
    _Out_ WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS *Parameters)
{
    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Size = WIFI_STRUCTURE_SIZE(WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS);
}

typedef struct _WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS
{
    ULONG Size;
    BOOLEAN FilterOnFrameAction;
    UINT8 ActionFrameCategory;
    UINT8 ActionFrameAction;
} WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS;

FORCEINLINE
VOID
WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS_INIT(
    _Out_ WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS *Parameters)
{
    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Size = WIFI_STRUCTURE_SIZE(WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
WIFI_POWER_OFFLOAD_TYPE
(NTAPI *PFN_WIFIPOWEROFFLOADGETTYPE)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
WIFI_POWER_OFFLOAD_TYPE
WifiPowerOffloadGetType(
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload)
{
    return ((PFN_WIFIPOWEROFFLOADGETTYPE)WifiFunctions[WifiPowerOffloadGetTypeTableIndex])(
        WifiDriverGlobals, WifiPowerOffload);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
(NTAPI *PFN_WIFIPOWEROFFLOADGETADAPTER)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NETADAPTER
WifiPowerOffloadGetAdapter(
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload)
{
    return ((PFN_WIFIPOWEROFFLOADGETADAPTER)WifiFunctions[WifiPowerOffloadGetAdapterTableIndex])(
        WifiDriverGlobals, WifiPowerOffload);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_WIFIPOWEROFFLOADGET80211RSNREKEYPARAMETERS)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload,
    _Inout_ WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
WifiPowerOffloadGet80211RSNRekeyParameters(
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload,
    _Inout_ WIFI_POWER_OFFLOAD_80211RSNREKEY_PARAMETERS *Parameters)
{
    ((PFN_WIFIPOWEROFFLOADGET80211RSNREKEYPARAMETERS)WifiFunctions[WifiPowerOffloadGet80211RSNRekeyParametersTableIndex])(
        WifiDriverGlobals, WifiPowerOffload, Parameters);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_WIFIPOWEROFFLOADGETACTIONFRAMEWAKEPATTERNPARAMETERS)(
    _In_ PWIFI_DRIVER_GLOBALS DriverGlobals,
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload,
    _Inout_ WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS *Parameters);

/* Newer than the always available set, so an older framework reports it missing */
_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
WifiPowerOffloadGetActionFrameWakePatternParameters(
    _In_ WIFIPOWEROFFLOAD WifiPowerOffload,
    _Inout_ WIFI_POWER_OFFLOAD_ACTION_FRAME_WAKE_PATTERN_PARAMETERS *Parameters)
{
#if !defined(WIFI_EVERYTHING_ALWAYS_AVAILABLE)
    if (!WIFI_IS_FUNCTION_AVAILABLE(WifiPowerOffloadGetActionFrameWakePatternParameters))
    {
        ((PFN_WDFDRIVERERRORREPORTAPIMISSING)WdfFunctions[WdfDriverErrorReportApiMissingTableIndex])(
            WdfDriverGlobals,
            WdfGetDriver(),
            WifiFrameworkExtensionName,
            WifiPowerOffloadGetActionFrameWakePatternParametersTableIndex,
            FALSE);
        return;
    }
#endif
    ((PFN_WIFIPOWEROFFLOADGETACTIONFRAMEWAKEPATTERNPARAMETERS)WifiFunctions[WifiPowerOffloadGetActionFrameWakePatternParametersTableIndex])(
        WifiDriverGlobals, WifiPowerOffload, Parameters);
}

#ifdef __cplusplus
}
#endif
