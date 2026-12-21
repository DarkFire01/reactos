/*
 * PROJECT:     ReactOS wireless networking
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Wi-Fi requests shared by Settings and the notification area
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wlanapi.h>

#define WM_WIFI_DONE                (WM_APP + 1)

/* The longest WPA passphrase, a 64 digit hex key is not taken by the supplicant */
#define ST_PASSPHRASE_MAX           63
#define ST_PASSPHRASE_MIN           8

typedef enum _ST_WIFI_OPERATION
{
    StWifiStatus,
    StWifiRefresh,
    StWifiScan,
    StWifiConnect,
    StWifiDisconnect
} ST_WIFI_OPERATION;

/* One request for the Wi-Fi worker, it fills in the results and posts it back */
typedef struct _ST_WIFI_JOB
{
    HWND Window;
    ST_WIFI_OPERATION Operation;
    BOOL Quiet;
    BOOL HaveInterface;
    GUID InterfaceGuid;
    WLAN_AVAILABLE_NETWORK Network;
    WCHAR Passphrase[ST_PASSPHRASE_MAX + 1];

    DWORD ListError;
    DWORD OpenError;
    DWORD Error;
    PWLAN_INTERFACE_INFO_LIST Interfaces;
    PWLAN_AVAILABLE_NETWORK_LIST Networks;
    BOOL Connected;
    WLAN_CONNECTION_ATTRIBUTES Connection;
} ST_WIFI_JOB, *PST_WIFI_JOB;

VOID
StSsidText(
    _In_ const DOT11_SSID *Ssid,
    _Out_writes_(Count) LPWSTR Text,
    _In_ DWORD Count);

BOOL
StSameSsid(
    _In_ const DOT11_SSID *A,
    _In_ const DOT11_SSID *B);

LPCWSTR
StSecurityText(
    _In_ const WLAN_AVAILABLE_NETWORK *Network);

BOOL
StCanJoin(
    _In_ const WLAN_AVAILABLE_NETWORK *Network);

VOID
StFreeJob(
    _In_ PST_WIFI_JOB Job);

DWORD
WINAPI
StWifiWorker(
    _In_ LPVOID Parameter);
