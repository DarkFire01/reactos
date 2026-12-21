/*
 * PROJECT:     ReactOS wireless networking
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Wi-Fi requests shared by Settings and the notification area
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <windows.h>
#include <strsafe.h>
#include "wifi.h"

VOID
StSsidText(
    _In_ const DOT11_SSID *Ssid,
    _Out_writes_(Count) LPWSTR Text,
    _In_ DWORD Count)
{
    int Length;
    ULONG SsidLength = min(Ssid->uSSIDLength, (ULONG)sizeof(Ssid->ucSSID));

    Length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCSTR)Ssid->ucSSID,
                                 (int)SsidLength, Text, (int)Count - 1);
    if (Length <= 0)
    {
        Length = MultiByteToWideChar(CP_ACP, 0, (LPCSTR)Ssid->ucSSID,
                                     (int)SsidLength, Text, (int)Count - 1);
    }

    if (Length < 0)
        Length = 0;
    Text[Length] = UNICODE_NULL;
}

BOOL
StSameSsid(
    _In_ const DOT11_SSID *A,
    _In_ const DOT11_SSID *B)
{
    if (A->uSSIDLength != B->uSSIDLength || A->uSSIDLength > sizeof(A->ucSSID))
        return FALSE;

    return RtlEqualMemory(A->ucSSID, B->ucSSID, A->uSSIDLength);
}

LPCWSTR
StSecurityText(
    _In_ const WLAN_AVAILABLE_NETWORK *Network)
{
    if (!Network->bSecurityEnabled)
        return L"Open";

    switch (Network->dot11DefaultAuthAlgorithm)
    {
        case DOT11_AUTH_ALGO_RSNA_PSK:
            return L"WPA2-Personal";
        case DOT11_AUTH_ALGO_WPA_PSK:
            return L"WPA-Personal";
        case DOT11_AUTH_ALGO_RSNA:
            return L"WPA2-Enterprise";
        case DOT11_AUTH_ALGO_WPA:
            return L"WPA-Enterprise";
        case DOT11_AUTH_ALGO_80211_OPEN:
        case DOT11_AUTH_ALGO_80211_SHARED_KEY:
            return L"WEP";
        default:
            return L"Secured";
    }
}

/* The supplicant does open networks and the pre-shared key handshake only */
BOOL
StCanJoin(
    _In_ const WLAN_AVAILABLE_NETWORK *Network)
{
    if (!Network->bSecurityEnabled)
        return TRUE;

    return (Network->dot11DefaultAuthAlgorithm == DOT11_AUTH_ALGO_RSNA_PSK ||
            Network->dot11DefaultAuthAlgorithm == DOT11_AUTH_ALGO_WPA_PSK);
}

/* Profile values are XML text, so the markup characters are written as entities */
static
VOID
StXmlEscape(
    _In_ LPCWSTR Text,
    _Out_writes_(Count) LPWSTR Escaped,
    _In_ DWORD Count)
{
    Escaped[0] = UNICODE_NULL;

    for (; *Text; Text++)
    {
        WCHAR One[2] = { *Text, UNICODE_NULL };
        LPCWSTR Part = One;

        switch (*Text)
        {
            case L'&': Part = L"&amp;"; break;
            case L'<': Part = L"&lt;"; break;
            case L'>': Part = L"&gt;"; break;
            case L'"': Part = L"&quot;"; break;
            case L'\'': Part = L"&apos;"; break;
        }

        if (FAILED(StringCchCatW(Escaped, Count, Part)))
            break;
    }
}

VOID
StFreeJob(
    _In_ PST_WIFI_JOB Job)
{
    if (Job->Interfaces)
        WlanFreeMemory(Job->Interfaces);
    if (Job->Networks)
        WlanFreeMemory(Job->Networks);
    SecureZeroMemory(Job->Passphrase, sizeof(Job->Passphrase));
    HeapFree(GetProcessHeap(), 0, Job);
}

static
DWORD
StWifiJoin(
    _In_ HANDLE Client,
    _In_ const GUID *Interface,
    _In_ const WLAN_AVAILABLE_NETWORK *Network,
    _In_ LPCWSTR Passphrase)
{
    static const WCHAR Format[] =
        L"<?xml version=\"1.0\"?>"
        L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">"
        L"<name>%s</name>"
        L"<SSIDConfig><SSID><name>%s</name></SSID></SSIDConfig>"
        L"<connectionType>ESS</connectionType>"
        L"<connectionMode>manual</connectionMode>"
        L"<MSM><security>"
        L"<authEncryption>"
        L"<authentication>%s</authentication>"
        L"<encryption>%s</encryption>"
        L"<useOneX>false</useOneX>"
        L"</authEncryption>"
        L"<sharedKey>"
        L"<keyType>passPhrase</keyType>"
        L"<protected>false</protected>"
        L"<keyMaterial>%s</keyMaterial>"
        L"</sharedKey>"
        L"</security></MSM>"
        L"</WLANProfile>";
    WLAN_CONNECTION_PARAMETERS Parameters;
    DOT11_SSID Ssid = Network->dot11Ssid;
    WCHAR Name[DOT11_SSID_MAX_LENGTH + 1];
    WCHAR SafeName[DOT11_SSID_MAX_LENGTH * 6 + 1];
    WCHAR SafeKey[ST_PASSPHRASE_MAX * 6 + 1];
    LPWSTR Xml;
    DWORD XmlCount = 2048;
    DWORD Error;

    ZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.pDot11Ssid = &Ssid;
    Parameters.dot11BssType = dot11_BSS_type_infrastructure;

    if (!Network->bSecurityEnabled)
    {
        Parameters.wlanConnectionMode = wlan_connection_mode_discovery_unsecure;
        return WlanConnect(Client, Interface, &Parameters, NULL);
    }

    Xml = HeapAlloc(GetProcessHeap(), 0, XmlCount * sizeof(*Xml));
    if (!Xml)
        return ERROR_NOT_ENOUGH_MEMORY;

    StSsidText(&Network->dot11Ssid, Name, _countof(Name));
    StXmlEscape(Name, SafeName, _countof(SafeName));
    StXmlEscape(Passphrase, SafeKey, _countof(SafeKey));

    StringCchPrintfW(Xml, XmlCount, Format, SafeName, SafeName,
                     (Network->dot11DefaultAuthAlgorithm == DOT11_AUTH_ALGO_WPA_PSK) ? L"WPAPSK" : L"WPA2PSK",
                     (Network->dot11DefaultCipherAlgorithm == DOT11_CIPHER_ALGO_TKIP) ? L"TKIP" : L"AES",
                     SafeKey);

    Parameters.wlanConnectionMode = wlan_connection_mode_temporary_profile;
    Parameters.strProfile = Xml;
    Error = WlanConnect(Client, Interface, &Parameters, NULL);

    SecureZeroMemory(SafeKey, sizeof(SafeKey));
    SecureZeroMemory(Xml, XmlCount * sizeof(*Xml));
    HeapFree(GetProcessHeap(), 0, Xml);
    return Error;
}

static
VOID
StWifiReadState(
    _In_ HANDLE Client,
    _Inout_ PST_WIFI_JOB Job)
{
    PWLAN_CONNECTION_ATTRIBUTES Attributes = NULL;
    DWORD Size = 0;

    if (Job->Operation != StWifiStatus)
        Job->ListError = WlanGetAvailableNetworkList(Client, &Job->InterfaceGuid, 0, NULL, &Job->Networks);

    if (WlanQueryInterface(Client, &Job->InterfaceGuid, wlan_intf_opcode_current_connection,
                           NULL, &Size, (PVOID *)&Attributes, NULL) == ERROR_SUCCESS &&
        Attributes && Size >= sizeof(*Attributes))
    {
        Job->Connection = *Attributes;
        Job->Connected = (Attributes->isState == wlan_interface_state_connected);
    }

    if (Attributes)
        WlanFreeMemory(Attributes);

    /* Some adapters report the connection only in the list of networks. */
    if (!Job->Connected && Job->Networks)
    {
        for (DWORD i = 0; i < Job->Networks->dwNumberOfItems; ++i)
        {
            PWLAN_AVAILABLE_NETWORK Network = &Job->Networks->Network[i];
            if (!(Network->dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED))
                continue;

            Job->Connected = TRUE;
            Job->Connection.isState = wlan_interface_state_connected;
            Job->Connection.wlanAssociationAttributes.dot11Ssid = Network->dot11Ssid;
            Job->Connection.wlanAssociationAttributes.wlanSignalQuality = Network->wlanSignalQuality;
            Job->Connection.wlanSecurityAttributes.bSecurityEnabled = Network->bSecurityEnabled;
            Job->Connection.wlanSecurityAttributes.dot11AuthAlgorithm = Network->dot11DefaultAuthAlgorithm;
            break;
        }
    }
}

DWORD
WINAPI
StWifiWorker(
    _In_ LPVOID Parameter)
{
    PST_WIFI_JOB Job = Parameter;
    HANDLE Client = NULL;
    DWORD Version = 0;
    DWORD Index = 0;
    DWORD i;

    Job->OpenError = WlanOpenHandle(WLAN_API_VERSION_2_0, NULL, &Version, &Client);
    if (Job->OpenError != ERROR_SUCCESS)
    {
        Client = NULL;
        goto Done;
    }

    Job->Error = WlanEnumInterfaces(Client, NULL, &Job->Interfaces);
    if (Job->Error != ERROR_SUCCESS || !Job->Interfaces || !Job->Interfaces->dwNumberOfItems)
        goto Done;

    /* Use the active adapter until the user picks a different one. */
    if (!Job->HaveInterface)
    {
        for (i = 0; i < Job->Interfaces->dwNumberOfItems; ++i)
        {
            if (Job->Interfaces->InterfaceInfo[i].isState == wlan_interface_state_connected)
            {
                Index = i;
                break;
            }
        }
    }
    else
    {
        for (i = 0; i < Job->Interfaces->dwNumberOfItems; i++)
        {
            if (IsEqualGUID(&Job->Interfaces->InterfaceInfo[i].InterfaceGuid, &Job->InterfaceGuid))
            {
                Index = i;
                break;
            }
        }
        if (i == Job->Interfaces->dwNumberOfItems &&
            (Job->Operation == StWifiConnect || Job->Operation == StWifiDisconnect))
        {
            Job->HaveInterface = FALSE;
            Job->Error = ERROR_DEVICE_NOT_CONNECTED;
            goto Done;
        }
    }
    Job->InterfaceGuid = Job->Interfaces->InterfaceInfo[Index].InterfaceGuid;
    Job->HaveInterface = TRUE;

    switch (Job->Operation)
    {
        case StWifiScan:
            Job->Error = WlanScan(Client, &Job->InterfaceGuid, NULL, NULL, NULL);
            break;

        case StWifiConnect:
            Job->Error = StWifiJoin(Client, &Job->InterfaceGuid, &Job->Network, Job->Passphrase);
            break;

        case StWifiDisconnect:
            Job->Error = WlanDisconnect(Client, &Job->InterfaceGuid, NULL);
            break;

        default:
            break;
    }
    SecureZeroMemory(Job->Passphrase, sizeof(Job->Passphrase));

    StWifiReadState(Client, Job);

Done:
    SecureZeroMemory(Job->Passphrase, sizeof(Job->Passphrase));
    if (Client)
        WlanCloseHandle(Client, NULL);

    if (!PostMessageW(Job->Window, WM_WIFI_DONE, 0, (LPARAM)Job))
        StFreeJob(Job);
    return 0;
}
