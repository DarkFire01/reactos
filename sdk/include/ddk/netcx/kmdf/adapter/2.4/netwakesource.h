/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx wake source objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _NET_WAKE_SOURCE_BITMAP_PARAMETERS
{
    ULONG Size;
    ULONG Id;
    UCHAR const *Pattern;
    SIZE_T PatternSize;
    UCHAR const *Mask;
    SIZE_T MaskSize;
} NET_WAKE_SOURCE_BITMAP_PARAMETERS;

FORCEINLINE
VOID
NET_WAKE_SOURCE_BITMAP_PARAMETERS_INIT(
    _Out_ NET_WAKE_SOURCE_BITMAP_PARAMETERS *Parameters)
{
    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Size = sizeof(*Parameters);
}

typedef struct _NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS
{
    ULONG Size;
    BOOLEAN MediaConnect;
    BOOLEAN MediaDisconnect;
} NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS;

FORCEINLINE
VOID
NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS_INIT(
    _Out_ NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS *Parameters)
{
    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Size = sizeof(*Parameters);
}

typedef enum _NET_WAKE_SOURCE_TYPE
{
    NetWakeSourceTypeBitmapPattern = 1,
    NetWakeSourceTypeMagicPacket,
    NetWakeSourceTypeMediaChange,
    NetWakeSourceTypePacketFilterMatch,
    NetWakeSourceTypeEapolPacket
} NET_WAKE_SOURCE_TYPE;

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NET_WAKE_SOURCE_TYPE
(NTAPI *PFN_NETWAKESOURCEGETTYPE)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NET_WAKE_SOURCE_TYPE
NetWakeSourceGetType(
    _In_ NETWAKESOURCE WakeSource)
{
    return ((PFN_NETWAKESOURCEGETTYPE)NetFunctions[NetWakeSourceGetTypeTableIndex])(
        NetDriverGlobals, WakeSource);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
NETADAPTER
(NTAPI *PFN_NETWAKESOURCEGETADAPTER)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
NETADAPTER
NetWakeSourceGetAdapter(
    _In_ NETWAKESOURCE WakeSource)
{
    return ((PFN_NETWAKESOURCEGETADAPTER)NetFunctions[NetWakeSourceGetAdapterTableIndex])(
        NetDriverGlobals, WakeSource);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETWAKESOURCEGETBITMAPPARAMETERS)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource,
    _Inout_ NET_WAKE_SOURCE_BITMAP_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetWakeSourceGetBitmapParameters(
    _In_ NETWAKESOURCE WakeSource,
    _Inout_ NET_WAKE_SOURCE_BITMAP_PARAMETERS *Parameters)
{
    ((PFN_NETWAKESOURCEGETBITMAPPARAMETERS)NetFunctions[NetWakeSourceGetBitmapParametersTableIndex])(
        NetDriverGlobals, WakeSource, Parameters);
}

typedef
_IRQL_requires_(PASSIVE_LEVEL)
WDFAPI
VOID
(NTAPI *PFN_NETWAKESOURCEGETMEDIACHANGEPARAMETERS)(
    _In_ PNET_DRIVER_GLOBALS DriverGlobals,
    _In_ NETWAKESOURCE WakeSource,
    _Inout_ NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS *Parameters);

_IRQL_requires_(PASSIVE_LEVEL)
FORCEINLINE
VOID
NetWakeSourceGetMediaChangeParameters(
    _In_ NETWAKESOURCE WakeSource,
    _Inout_ NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS *Parameters)
{
    ((PFN_NETWAKESOURCEGETMEDIACHANGEPARAMETERS)NetFunctions[NetWakeSourceGetMediaChangeParametersTableIndex])(
        NetDriverGlobals, WakeSource, Parameters);
}

#ifdef __cplusplus
}
#endif
