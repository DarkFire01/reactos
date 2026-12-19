/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device power transitions of the station port
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wdiwifi.h"
#include <wditypes.h>

#define NDEBUG
#include <debug.h>

/* The 802.11 reason a station gives when it leaves the BSS */
#define WDI_LEAVING_BSS_REASON              3

static
PWDI_PORT
WdiPowerStationPort(
    _In_ PWDI_ADAPTER Adapter)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Adapter->Ports); i++)
    {
        if (Adapter->Ports[i].InUse &&
            Adapter->Ports[i].NdisPortNumber == NDIS_DEFAULT_PORT_NUMBER)
        {
            return &Adapter->Ports[i];
        }
    }

    return NULL;
}

/* Sends WDI_SET_POWER_STATE. A sleep carries what wakes the device, or for
   an idle D2 why it suspends. Returns whether a resumed device lost its state */
static
BOOLEAN
WdiSendPowerState(
    _In_ PWDI_ADAPTER Adapter,
    _In_ NDIS_DEVICE_POWER_STATE State,
    _In_ BOOLEAN ArmedForWake,
    _In_ BOOLEAN SelectiveSuspend)
{
    UCHAR Tlvs[48];
    UINT32 PowerState = (UINT32)State;
    UINT32 DxReason;
    UINT32 WakeEvents[4];
    WDI_MESSAGE Response;
    NDIS_STATUS Status;
    const UCHAR *Value;
    USHORT ValueLength;
    BOOLEAN LostState = FALSE;
    ULONG Length;

    if (Adapter->ClientPowersDevice)
        return FALSE;

    Length = WdiTlvPut(Tlvs, WDI_TLV_POWER_STATE, &PowerState, sizeof(PowerState));

    if (State == NdisDeviceStateD2 && SelectiveSuspend)
    {
        DxReason = WDI_SET_POWER_DX_REASON_SELETIVE_SUSPEND;
        Length += WdiTlvPut(Tlvs + Length, WDI_TLV_SET_POWER_DX_REASON, &DxReason, sizeof(DxReason));
    }
    else if (State != NdisDeviceStateD0 && ArmedForWake)
    {
        WakeEvents[0] = Adapter->PmParameters.EnabledWoLPacketPatterns;
        WakeEvents[1] = Adapter->PmParameters.EnabledProtocolOffloads;
        WakeEvents[2] = Adapter->PmParameters.WakeUpFlags;
        WakeEvents[3] = Adapter->PmParameters.MediaSpecificWakeUpEvents;
        Length += WdiTlvPut(Tlvs + Length, WDI_TLV_ENABLE_WAKE_EVENTS, WakeEvents, sizeof(WakeEvents));
    }

    Status = WdiSendCommand(Adapter, WDI_SET_POWER_STATE, WDI_PORT_ID_ADAPTER, Tlvs, Length, FALSE, &Response);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("Setting D%d failed (0x%x), going on\n", State - 1, Status);
    }
    else if (Response.Length > sizeof(WDI_MESSAGE_HEADER) &&
             WdiTlvFind(Response.Buffer + sizeof(WDI_MESSAGE_HEADER),
                        Response.Length - sizeof(WDI_MESSAGE_HEADER),
                        WDI_TLV_ADAPTER_RESUME_REQUIRED,
                        &Value,
                        &ValueLength) &&
             ValueLength >= sizeof(UCHAR))
    {
        LostState = (Value[0] != 0);
    }

    WdiFreeMessage(&Response);
    return LostState;
}

_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiDisconnectStation(
    PWDI_ADAPTER Adapter,
    PWDI_PORT Port)
{
    WDI_MAC_ADDRESS Bssid;
    KIRQL OldIrql;
    NDIS_STATUS Status;
    UCHAR Parameters[8];
    UCHAR Tlvs[16];
    UINT16 Reason = WDI_LEAVING_BSS_REASON;
    ULONG Length;

    KeAcquireSpinLock(&Adapter->StationLock, &OldIrql);
    if (!Adapter->Connected)
    {
        KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
        return NDIS_STATUS_SUCCESS;
    }

    Bssid = Adapter->ConnectedBssid;
    KeReleaseSpinLock(&Adapter->StationLock, OldIrql);
    RtlCopyMemory(Parameters, Bssid.Address, sizeof(Bssid.Address));
    RtlCopyMemory(Parameters + sizeof(Adapter->ConnectedBssid.Address), &Reason, sizeof(Reason));
    Length = WdiTlvPut(Tlvs, WDI_TLV_DISCONNECT_PARAMETERS, Parameters, sizeof(Parameters));

    Status = WdiSendCommand(Adapter, WDI_TASK_DISCONNECT, Port->PortId, Tlvs, Length, TRUE, NULL);
    if (Status == NDIS_STATUS_SUCCESS)
        WdiClearAssociation(Adapter, &Bssid, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);

    return Status;
}

/**
 * @brief
 * Moves the adapter's station port to a device power state.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] State
 * NdisDeviceStateD0, D2 or D3. Other states leave the device alone.
 *
 * @param[in] ArmedForWake
 * Whether a sleep keeps the station associated and armed with the wake
 * events in Adapter->PmParameters. An unarmed D3 leaves the BSS first.
 *
 * @param[in] SelectiveSuspend
 * Whether a D2 is the device idling out rather than the system sleeping.
 *
 * @return
 * NDIS_STATUS_SUCCESS. A failure from the device is logged, never returned.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiSetPower(
    PWDI_ADAPTER Adapter,
    NDIS_DEVICE_POWER_STATE State,
    BOOLEAN ArmedForWake,
    BOOLEAN SelectiveSuspend)
{
    PWDI_PORT Port;

    PAGED_CODE();

    /* A connect or scan in flight finishes before the device changes state */
    WdiWaitForScan(Adapter);
    KeWaitForSingleObject(&Adapter->ConnectIdle, Executive, KernelMode, FALSE, NULL);

    Port = WdiPowerStationPort(Adapter);

    DPRINT1("Station going to D%d, %s for wake%s\n",
            State - 1, ArmedForWake ? "armed" : "not armed",
            SelectiveSuspend ? ", selective suspend" : "");

    switch (State)
    {
        case NdisDeviceStateD0:
            if (WdiSendPowerState(Adapter, State, FALSE, FALSE))
                DPRINT1("The device lost its state while asleep, restoring it is not supported\n");

            /* Wake arming covers one sleep; the OS sets it again before the next */
            Adapter->PmParametersValid = FALSE;

            if (Port != NULL && Adapter->ReconnectAtResume)
            {
                Adapter->ReconnectAtResume = FALSE;
                if (WdiStartConnect(Adapter) != NDIS_STATUS_SUCCESS)
                    DPRINT1("Reconnecting after resume did not start\n");
            }
            break;

        case NdisDeviceStateD2:
            WdiSendPowerState(Adapter, State, ArmedForWake, SelectiveSuspend);
            break;

        case NdisDeviceStateD3:
            if (!ArmedForWake && Port && Adapter->Connected)
            {
                Adapter->ReconnectAtResume = TRUE;
                WdiDisconnectStation(Adapter, Port);
            }

            WdiSendPowerState(Adapter, State, ArmedForWake, FALSE);
            break;

        default:
            DPRINT1("D%d is not a state the station port goes to\n", State - 1);
            break;
    }

    return NDIS_STATUS_SUCCESS;
}
