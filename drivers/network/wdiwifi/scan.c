/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Scanning for networks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 *
 * Scans run when the management service asks for one with
 * OID_DOT11_SCAN_REQUEST, and what they find goes to the debug log too.
 */

#include "wdiwifi.h"
#include <wditypes.h>

#define NDEBUG
#include <debug.h>

/**
 * @brief
 * Takes a BSS list the miniport indicated, adding new networks to the
 * adapter's table and refreshing ones already in it.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] Tlvs
 * The TLVs after the indication header.
 *
 * @param[in] Length
 * Their length.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiRecordBssList(
    PWDI_ADAPTER Adapter,
    const UCHAR *Tlvs,
    ULONG Length)
{
    const UCHAR *Value;
    USHORT ValueLength;
    USHORT Type;
    ULONG Offset = 0;
    WDI_BSS Bss;
    KIRQL OldIrql;
    ULONG i;

    while (WdiTlvNext(Tlvs, Length, &Offset, &Type, &Value, &ValueLength))
    {
        if (Type != WDI_TLV_BSS_ENTRY || !WdiParseBssEntry(Value, ValueLength, &Bss))
            continue;

        KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);
        for (i = 0; i < Adapter->BssCount; i++)
        {
            if (RtlEqualMemory(Adapter->Bss[i].Bssid.Address, Bss.Bssid.Address, sizeof(Bss.Bssid.Address)))
                break;
        }

        if (i < Adapter->BssCount)
        {
            /* Keep a name learned earlier when this frame had none */
            if (Bss.SsidLength == 0)
            {
                Bss.SsidLength = Adapter->Bss[i].SsidLength;
                RtlCopyMemory(Bss.Ssid, Adapter->Bss[i].Ssid, sizeof(Bss.Ssid));
            }
            Adapter->Bss[i] = Bss;
        }
        else if (Adapter->BssCount < RTL_NUMBER_OF(Adapter->Bss))
        {
            Adapter->Bss[Adapter->BssCount++] = Bss;
        }
        KeReleaseSpinLock(&Adapter->BssLock, OldIrql);
    }
}

static
PCSTR
WdiBandName(
    _In_ UINT32 BandId)
{
    switch (BandId)
    {
        case WDI_BAND_ID_2400:  return "2.4 GHz";
        case WDI_BAND_ID_5000:  return "5 GHz";
        case WDI_BAND_ID_6000:  return "6 GHz";
        case WDI_BAND_ID_60000: return "60 GHz";
        case WDI_BAND_ID_900:   return "900 MHz";
        default:                return "?";
    }
}

static
VOID
WdiLogBssTable(
    _In_ PWDI_ADAPTER Adapter)
{
    WDI_BSS Bss;
    CHAR Name[sizeof(Bss.Ssid) + 1];
    ULONG Count;
    KIRQL OldIrql;
    ULONG i;
    ULONG j;

    KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);
    Count = Adapter->BssCount;
    KeReleaseSpinLock(&Adapter->BssLock, OldIrql);

    DPRINT1("WLAN scan found %lu network%s\n", Count, Count == 1 ? "" : "s");

    for (i = 0; i < Count; i++)
    {
        KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);
        Bss = Adapter->Bss[i];
        KeReleaseSpinLock(&Adapter->BssLock, OldIrql);

        /* Hidden networks send an empty or zeroed SSID */
        for (j = 0; j < Bss.SsidLength; j++)
            Name[j] = (Bss.Ssid[j] >= 0x20 && Bss.Ssid[j] < 0x7F) ? (CHAR)Bss.Ssid[j] : '?';
        Name[j] = ANSI_NULL;
        if (Bss.SsidLength == 0 || Bss.Ssid[0] == 0)
            strcpy(Name, "<hidden>");

        DPRINT1("  %-32s %02x:%02x:%02x:%02x:%02x:%02x  ch %3lu %-7s  %4ld dBm  quality %lu\n",
                Name,
                Bss.Bssid.Address[0], Bss.Bssid.Address[1], Bss.Bssid.Address[2],
                Bss.Bssid.Address[3], Bss.Bssid.Address[4], Bss.Bssid.Address[5],
                Bss.Channel, WdiBandName(Bss.BandId), Bss.Rssi, Bss.LinkQuality);
    }
}

/* What a scan request from above becomes. The dot11 scan types have the
   values of the WDI ones; the forced flag makes it a scan the user asked for */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiParseScanRequest(
    const DOT11_SCAN_REQUEST_V2 *Request,
    ULONG Length,
    PWDI_PENDING_SCAN *Scan)
{
    const DOT11_SSID *Ssids;
    PWDI_PENDING_SCAN NewScan;
    ULONG Room;
    ULONG SsidBytes;
    ULONG ScanType;
    ULONG i;

    *Scan = NULL;

    if (Length < (ULONG)FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer))
        return NDIS_STATUS_INVALID_LENGTH;
    Room = Length - FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer);

    /* The SSID list and the IEs both have to lie inside the buffer */
    if (Request->uNumOfdot11SSIDs > MAXULONG / sizeof(DOT11_SSID))
        return NDIS_STATUS_FAILURE;
    SsidBytes = Request->uNumOfdot11SSIDs * sizeof(DOT11_SSID);
    if (Request->udot11SSIDsOffset > MAXULONG - SsidBytes)
        return NDIS_STATUS_FAILURE;
    if (Request->udot11SSIDsOffset + SsidBytes > Room)
        return NDIS_STATUS_INVALID_LENGTH;
    if (Request->uIEsOffset > MAXULONG - Request->uIEsLength)
        return NDIS_STATUS_FAILURE;
    if (Request->uIEsOffset + Request->uIEsLength > Room)
        return NDIS_STATUS_INVALID_LENGTH;

    /* The IEs go down as one TLV */
    if (Request->uIEsLength > MAXUSHORT)
        return NDIS_STATUS_INVALID_LENGTH;

    if (Request->dot11BSSType != dot11_BSS_type_infrastructure &&
        Request->dot11BSSType != dot11_BSS_type_independent &&
        Request->dot11BSSType != dot11_BSS_type_any)
    {
        return NDIS_STATUS_NOT_SUPPORTED;
    }

    ScanType = (ULONG)Request->dot11ScanType & ~(ULONG)dot11_scan_type_forced;
    if (ScanType != dot11_scan_type_active &&
        ScanType != dot11_scan_type_passive &&
        ScanType != dot11_scan_type_auto)
    {
        return NDIS_STATUS_NOT_SUPPORTED;
    }

    Ssids = (const DOT11_SSID *)(Request->ucBuffer + Request->udot11SSIDsOffset);
    for (i = 0; i < Request->uNumOfdot11SSIDs; i++)
    {
        if (Ssids[i].uSSIDLength > DOT11_SSID_MAX_LENGTH)
            return NDIS_STATUS_INVALID_LENGTH;
    }

    /* Both lengths fit in Room, so neither the sum nor the header overflows */
    NewScan = ExAllocatePoolWithTag(NonPagedPool,
                                    FIELD_OFFSET(WDI_PENDING_SCAN, Data) + (SIZE_T)SsidBytes + Request->uIEsLength,
                                    WDI_TAG);
    if (NewScan == NULL)
        return NDIS_STATUS_RESOURCES;

    NewScan->RequestId = NULL;
    RtlCopyMemory(NewScan->Bssid.Address, Request->dot11BSSID, sizeof(NewScan->Bssid.Address));
    NewScan->ScanType = ScanType;
    NewScan->Trigger = ((ULONG)Request->dot11ScanType & (ULONG)dot11_scan_type_forced) ?
                       WDI_SCAN_TRIGGER_MANUAL : WDI_SCAN_TRIGGER_BACKGROUND;

    NewScan->SsidCount = Request->uNumOfdot11SSIDs;
    NewScan->Ssids = (PDOT11_SSID)NewScan->Data;
    RtlCopyMemory(NewScan->Ssids, Ssids, SsidBytes);

    NewScan->IeLength = Request->uIEsLength;
    NewScan->Ies = NewScan->Data + SsidBytes;
    RtlCopyMemory(NewScan->Ies, Request->ucBuffer + Request->uIEsOffset, Request->uIEsLength);

    *Scan = NewScan;
    return NDIS_STATUS_SUCCESS;
}

/* Runs one scan on the station port and reads back what it found */
static
NDIS_STATUS
WdiRunScan(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PCWDI_PENDING_SCAN Scan)
{
    PWDI_PORT Port = NULL;
    NDIS_STATUS Status;
    KIRQL OldIrql;
    UCHAR Tlv[8];
    PUCHAR Tlvs;
    ULONG Length;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Adapter->Ports); i++)
    {
        if (Adapter->Ports[i].InUse && Adapter->Ports[i].NdisPortNumber == NDIS_DEFAULT_PORT_NUMBER)
        {
            Port = &Adapter->Ports[i];
            break;
        }
    }

    if (Port == NULL)
        return NDIS_STATUS_INVALID_STATE;

    /* A radio that is off is not asked to scan */
    if (!Adapter->Caps.HardwareRadioOn || !Adapter->Caps.SoftwareRadioOn)
    {
        DPRINT1("WLAN scan refused, radio hardware %s software %s\n",
                Adapter->Caps.HardwareRadioOn ? "on" : "off",
                Adapter->Caps.SoftwareRadioOn ? "on" : "off");
        return NDIS_STATUS_FAILURE;
    }

    KeAcquireSpinLock(&Adapter->BssLock, &OldIrql);
    Adapter->BssCount = 0;
    KeReleaseSpinLock(&Adapter->BssLock, OldIrql);

    Length = WdiBuildScan(Scan, NULL);
    Tlvs = ExAllocatePoolWithTag(PagedPool, Length, WDI_TAG);
    if (Tlvs == NULL)
        return NDIS_STATUS_RESOURCES;
    WdiBuildScan(Scan, Tlvs);

    DPRINT1("WLAN scan started on port %u, type %lu, trigger %lu, %lu SSIDs, %lu IE bytes\n",
            Port->PortId, Scan->ScanType, Scan->Trigger, Scan->SsidCount, Scan->IeLength);

    Status = WdiSendCommand(Adapter, WDI_TASK_SCAN, Port->PortId, Tlvs, Length, TRUE, NULL);
    ExFreePoolWithTag(Tlvs, WDI_TAG);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("WLAN scan failed (0x%x)\n", Status);
        return Status;
    }

    /* A miniport that keeps its own BSS cache hands it over when asked */
    if (Adapter->BssCount == 0)
    {
        WDI_MESSAGE Response;

        Length = WdiTlvPut(Tlv, WDI_TLV_SSID, NULL, 0);
        Status = WdiSendCommand(Adapter, WDI_GET_BSS_ENTRY_LIST, Port->PortId, Tlv, Length, FALSE, &Response);
        if (Status == NDIS_STATUS_SUCCESS && Response.Length > sizeof(WDI_MESSAGE_HEADER))
        {
            WdiRecordBssList(Adapter, Response.Buffer + sizeof(WDI_MESSAGE_HEADER),
                             Response.Length - sizeof(WDI_MESSAGE_HEADER));
        }
        WdiFreeMessage(&Response);
    }

    WdiLogBssTable(Adapter);
    return NDIS_STATUS_SUCCESS;
}

/* Runs the queued scan requests one after another, newest wins */
static
VOID
NTAPI
WdiScanWorker(
    _In_ PVOID WorkItemContext,
    _In_ NDIS_HANDLE NdisIoWorkItemHandle)
{
    PWDI_ADAPTER Adapter = WorkItemContext;
    PWDI_PENDING_SCAN Scan;
    NDIS_STATUS Status;
    PVOID RequestId;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(NdisIoWorkItemHandle);

    for (;;)
    {
        KeAcquireSpinLock(&Adapter->ScanLock, &OldIrql);
        Scan = Adapter->NextScan;
        Adapter->NextScan = NULL;
        if (Scan == NULL)
        {
            Adapter->ScanRunning = FALSE;
            KeSetEvent(&Adapter->ScanIdle, IO_NO_INCREMENT, FALSE);
        }
        KeReleaseSpinLock(&Adapter->ScanLock, OldIrql);

        if (Scan == NULL)
            break;

        RequestId = Scan->RequestId;
        Status = WdiRunScan(Adapter, Scan);
        ExFreePoolWithTag(Scan, WDI_TAG);

        /* The networks are read with OID_DOT11_ENUM_BSS_LIST */
        WdiIndicateScanConfirm(Adapter, RequestId, Status);
    }
}

/**
 * @brief
 * Queues a scan for the station port. A scan already running is let finish
 * and this one runs after it. One still waiting is dropped with an aborted confirm.
 *
 * @param[in] Adapter
 * The adapter, brought up.
 *
 * @param[in] Scan
 * The scan, from WdiParseScanRequest. The scan code frees it.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiStartScan(
    PWDI_ADAPTER Adapter,
    PWDI_PENDING_SCAN Scan)
{
    PWDI_PENDING_SCAN Replaced;
    PVOID RequestId;
    BOOLEAN Queue;
    KIRQL OldIrql;

    if (Adapter->ScanWorkItem == NULL)
    {
        RequestId = Scan->RequestId;
        ExFreePoolWithTag(Scan, WDI_TAG);
        WdiIndicateScanConfirm(Adapter, RequestId, NDIS_STATUS_FAILURE);
        return;
    }

    KeAcquireSpinLock(&Adapter->ScanLock, &OldIrql);
    Replaced = Adapter->NextScan;
    Adapter->NextScan = Scan;
    Queue = !Adapter->ScanRunning;
    if (Queue)
    {
        Adapter->ScanRunning = TRUE;
        KeClearEvent(&Adapter->ScanIdle);
    }
    KeReleaseSpinLock(&Adapter->ScanLock, OldIrql);

    /* Every request gets its confirm, even one that never ran */
    if (Replaced != NULL)
    {
        RequestId = Replaced->RequestId;
        ExFreePoolWithTag(Replaced, WDI_TAG);
        WdiIndicateScanConfirm(Adapter, RequestId, NDIS_STATUS_REQUEST_ABORTED);
    }

    if (Queue)
        NdisQueueIoWorkItem(Adapter->ScanWorkItem, WdiScanWorker, Adapter);
}

/**
 * @brief
 * Waits for a scan in flight to finish.
 *
 * @param[in] Adapter
 * The adapter.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiWaitForScan(
    PWDI_ADAPTER Adapter)
{
    KeWaitForSingleObject(&Adapter->ScanIdle, Executive, KernelMode, FALSE, NULL);
}
