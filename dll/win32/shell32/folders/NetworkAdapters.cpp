#include <precomp.h>
#include <iphlpapi.h>
#include <netcon.h>
#include <wlanapi.h>
#include "NetworkAdapters.h"

namespace Panel
{
PCWSTR
NetworkAdapter::State() const
{
    if (Disabled)
        return L"Disabled";
    if (Problem)
        return L"Device error";
    if (!Index)
        return L"Not available";
    if (!Linked)
        return Wireless ? L"Not connected" : L"Disconnected";
    if (!Address[0])
        return L"No IPv4 address";
    if (!HasAddress())
        return L"Limited connectivity";
    return HasRoute() ? L"Connected" : L"Local network only";
}

namespace
{
void
ReadAddress(
    _Out_writes_(16) PWSTR Address,
    _In_ const IP_ADDR_STRING &Source)
{
    if (strcmp(Source.IpAddress.String, "0.0.0.0"))
        MultiByteToWideChar(CP_ACP, 0, Source.IpAddress.String, -1, Address, 16);
}

void
ReadDns(
    _Inout_ NetworkAdapter &Adapter)
{
    ULONG bytes = 0;
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        CComHeapPtr<IP_PER_ADAPTER_INFO> info;
        if (bytes && !info.AllocateBytes(bytes))
            break;
        DWORD error = GetPerAdapterInfo(Adapter.Index, info, &bytes);
        if (error == NO_ERROR && info)
            ReadAddress(Adapter.Dns, info->DnsServerList);
        if (error != ERROR_BUFFER_OVERFLOW)
            break;
    }
}

void
ReadName(
    _Inout_ NetworkAdapter &Adapter)
{
    GUID guid;
    if (Adapter.Id[0] != L'{' || FAILED(IIDFromString(Adapter.Id, &guid)))
        return;
    WCHAR path[180];
    StringCchPrintfW(path, ARRAYSIZE(path),
                     L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection",
                     Adapter.Id);
    DWORD size = sizeof(Adapter.Name);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Name", RRF_RT_REG_SZ, NULL, Adapter.Name, &size))
        Adapter.Name[0] = 0;
}

DWORD
ReadInterfaces(
    _Inout_ NetworkList &List)
{
    ULONG bytes = 0;
    CComHeapPtr<IP_ADAPTER_INFO> buffer;
    DWORD error = GetAdaptersInfo(NULL, &bytes);
    for (int i = 0; i < 3 && error == ERROR_BUFFER_OVERFLOW; ++i)
    {
        buffer.Free();
        if (!buffer.AllocateBytes(bytes))
            return ERROR_OUTOFMEMORY;
        error = GetAdaptersInfo(buffer, &bytes);
    }
    if (error)
        return error == ERROR_NO_DATA ? NO_ERROR : error;
    for (const IP_ADAPTER_INFO *info = buffer; info; info = info->Next)
    {
        if (info->Type == MIB_IF_TYPE_LOOPBACK)
            continue;
        NetworkAdapter adapter = {};
        adapter.Index = info->Index;
        adapter.Dhcp = info->DhcpEnabled != 0;
        MultiByteToWideChar(CP_ACP, 0, info->AdapterName, -1, adapter.Id, ARRAYSIZE(adapter.Id));
        MultiByteToWideChar(CP_ACP, 0, info->Description, -1, adapter.Device, ARRAYSIZE(adapter.Device));
        ReadName(adapter);
        MIB_IFROW row = {};
        row.dwIndex = adapter.Index;
        if (!GetIfEntry(&row))
        {
            adapter.Linked = row.dwOperStatus == MIB_IF_OPER_STATUS_OPERATIONAL ||
                             row.dwOperStatus == MIB_IF_OPER_STATUS_CONNECTED;
        }
        adapter.Wireless = info->Type == IF_TYPE_IEEE80211 || row.dwType == IF_TYPE_IEEE80211;
        ReadAddress(adapter.Address, info->IpAddressList);
        ReadAddress(adapter.Gateway, info->GatewayList);
        MultiByteToWideChar(CP_ACP, 0, info->IpAddressList.IpMask.String, -1, adapter.Mask, ARRAYSIZE(adapter.Mask));
        for (UINT n = 0; n < min(info->AddressLength, ARRAYSIZE(info->Address)); ++n)
        {
            StringCchPrintfW(adapter.Mac + 3 * n, ARRAYSIZE(adapter.Mac) - 3 * n,
                             n + 1 < info->AddressLength ? L"%02X-" : L"%02X", info->Address[n]);
        }
        if (adapter.Linked)
            ReadDns(adapter);
        if (!List.Items.Add(adapter))
            return ERROR_OUTOFMEMORY;
    }
    return NO_ERROR;
}

NetworkAdapter *
Lookup(
    _Inout_ NetworkList &List,
    _In_z_ PCWSTR Id)
{
    for (int i = 0; i < List.Items.GetSize(); ++i)
    {
        if (!lstrcmpiW(Id, List.Items[i].Id))
            return &List.Items[i];
    }
    return NULL;
}

HRESULT
ReadConnections(
    _Inout_opt_ NetworkList *List,
    _In_opt_z_ PCWSTR Target,
    _COM_Outptr_opt_ INetConnection **Result)
{
    CComPtr<INetConnectionManager> manager;
    HRESULT hr = CoCreateInstance(CLSID_ConnectionManager, NULL, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARG(INetConnectionManager, &manager));
    if (FAILED(hr))
        return hr;
    CComPtr<IEnumNetConnection> items;
    hr = manager->EnumConnections(NCME_DEFAULT, &items);
    if (FAILED(hr))
        return hr;
    for (;;)
    {
        ULONG fetched;
        CComPtr<INetConnection> connection;
        hr = items->Next(1, &connection, &fetched);
        if (hr != S_OK)
            return hr == S_FALSE ? (Target ? HRESULT_FROM_WIN32(ERROR_NOT_FOUND) : S_OK) : hr;
        NETCON_PROPERTIES *props;
        if (FAILED(connection->GetProperties(&props)))
            continue;
        NetworkAdapter extra = {};
        StringFromGUID2(props->guidId, extra.Id, ARRAYSIZE(extra.Id));
        if (Target && Result && !lstrcmpiW(Target, extra.Id))
        {
            *Result = connection.Detach();
            NcFreeNetconProperties(props);
            return S_OK;
        }
        if (List)
        {
            NetworkAdapter *adapter = Lookup(*List, extra.Id);
            if (!adapter)
                adapter = &extra;
            adapter->Present = true;
            adapter->Disabled = props->Status == NCS_HARDWARE_DISABLED;
            adapter->Problem = props->Status == NCS_HARDWARE_MALFUNCTION;
            if (adapter->Disabled || adapter->Problem)
                adapter->Linked = false;
            if (props->pszwName)
                StringCchCopyW(adapter->Name, ARRAYSIZE(adapter->Name), props->pszwName);
            if (props->pszwDeviceName)
                StringCchCopyW(adapter->Device, ARRAYSIZE(adapter->Device), props->pszwDeviceName);
            if (adapter == &extra)
                List->Items.Add(extra);
        }
        NcFreeNetconProperties(props);
    }
}

void
ReadWireless(
    _Inout_ NetworkList &List)
{
    HANDLE client;
    DWORD version;
    if (WlanOpenHandle(WLAN_API_VERSION_2_0, NULL, &version, &client))
        return;
    PWLAN_INTERFACE_INFO_LIST radios = NULL;
    if (!WlanEnumInterfaces(client, NULL, &radios) && radios)
    {
        for (DWORD i = 0; i < radios->dwNumberOfItems; ++i)
        {
            const WLAN_INTERFACE_INFO &radio = radios->InterfaceInfo[i];
            WCHAR id[39];
            StringFromGUID2(radio.InterfaceGuid, id, ARRAYSIZE(id));
            NetworkAdapter *adapter = Lookup(List, id);
            if (!adapter)
                continue;
            adapter->Wireless = true;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES data = NULL;
            if (!WlanQueryInterface(client, &radio.InterfaceGuid, wlan_intf_opcode_current_connection,
                                    NULL, &size, (PVOID *)&data, NULL) && data && size >= sizeof(*data) &&
                data->isState == wlan_interface_state_connected)
            {
                const DOT11_SSID &ssid = data->wlanAssociationAttributes.dot11Ssid;
                int length = min(ssid.uSSIDLength, ARRAYSIZE(ssid.ucSSID));
                MultiByteToWideChar(CP_UTF8, 0, (PCSTR)ssid.ucSSID, length, adapter->Ssid, ARRAYSIZE(adapter->Ssid) - 1);
                adapter->Signal = data->wlanAssociationAttributes.wlanSignalQuality;
            }
            if (data)
                WlanFreeMemory(data);
        }
        WlanFreeMemory(radios);
    }
    WlanCloseHandle(client, NULL);
}

DWORD
WINAPI
Collect(
    _In_ PVOID Context)
{
    NetworkList *list = static_cast<NetworkList *>(Context);
    list->Error = ReadInterfaces(*list);
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr))
    {
        ReadConnections(list, NULL, NULL);
        CoUninitialize();
    }
    if (list->Items.GetSize())
        ReadWireless(*list);
    for (int i = 0; i < list->Items.GetSize(); ++i)
    {
        NetworkAdapter &adapter = list->Items[i];
        if (!adapter.Name[0])
            StringCchPrintfW(adapter.Name, ARRAYSIZE(adapter.Name), L"%s %lu",
                             adapter.Wireless ? L"Wi-Fi" : L"Network adapter", adapter.Index);
    }
    InterlockedExchange(&list->Complete, TRUE);
    list->Release();
    return 0;
}
}

NetworkList *
NetworkList::Start()
{
    NetworkList *list = new NetworkList();
    if (!list)
        return NULL;
    list->References = 2;
    if (!SHCreateThread(Collect, list, CTF_PROCESS_REF, NULL))
    {
        delete list;
        return NULL;
    }
    return list;
}

void
NetworkList::Release()
{
    if (!InterlockedDecrement(&References))
        delete this;
}

bool
NetworkList::Equal(
    _In_ const NetworkList &Other) const
{
    if (Error != Other.Error || Items.GetSize() != Other.Items.GetSize())
        return false;
    for (int i = 0; i < Items.GetSize(); ++i)
    {
        if (memcmp(&Items[i], &Other.Items[i], sizeof(Items[i])))
            return false;
    }
    return true;
}

void
ReadTraffic(
    _In_ const NetworkAdapter &Adapter,
    _Out_writes_(128) PWSTR Speed,
    _Out_writes_(128) PWSTR Outgoing,
    _Out_writes_(128) PWSTR Incoming)
{
    MIB_IFROW row = {};
    row.dwIndex = Adapter.Index;
    if (!Adapter.Index || GetIfEntry(&row))
    {
        StringCchCopyW(Speed, 128, L"Unavailable");
        *Outgoing = *Incoming = 0;
        return;
    }
    if (row.dwSpeed >= 1000000)
        StringCchPrintfW(Speed, 128, L"%lu Mbps", row.dwSpeed / 1000000);
    else if (row.dwSpeed)
        StringCchPrintfW(Speed, 128, L"%lu Kbps", row.dwSpeed / 1000);
    else
        StringCchCopyW(Speed, 128, L"Unknown");
    StrFormatByteSizeW(row.dwOutOctets, Outgoing, 128);
    StrFormatByteSizeW(row.dwInOctets, Incoming, 128);
}

HRESULT
ChangeDeviceState(
    _In_ const NetworkAdapter &Adapter)
{
    CComPtr<INetConnection> connection;
    HRESULT hr = ReadConnections(NULL, Adapter.Id, &connection);
    if (FAILED(hr))
        return hr;
    return Adapter.Disabled ? connection->Connect() : connection->Disconnect();
}

static BOOL
CALLBACK
AddPage(
    _In_ HPROPSHEETPAGE Page, _In_ LPARAM Data)
{
    auto sheet = (PROPSHEETHEADERW *)Data;
    if (sheet->nPages == MAXPROPPAGES)
        return FALSE;
    sheet->phpage[sheet->nPages++] = Page;
    return TRUE;
}

HRESULT
EditConnection(
    _In_ HWND Owner,
    _In_ const NetworkAdapter &Adapter,
    _In_opt_z_ PCWSTR NewName)
{
    CComPtr<INetConnection> connection;
    HRESULT hr = ReadConnections(NULL, Adapter.Id, &connection);
    if (FAILED(hr))
        return hr;
    if (NewName)
        return connection->Rename(NewName);
    CLSID id;
    hr = connection->GetUiObjectClassId(&id);
    if (FAILED(hr))
        return hr;
    CComPtr<INetConnectionPropertyUi> ui;
    hr = CoCreateInstance(id, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(INetConnectionPropertyUi, &ui));
    if (FAILED(hr))
        return hr;
    hr = ui->SetConnection(connection);
    if (FAILED(hr))
        return hr;
    HPROPSHEETPAGE pages[MAXPROPPAGES] = {};
    PROPSHEETHEADERW sheet = {sizeof(sheet)};
    sheet.dwFlags = PSH_NOCONTEXTHELP | PSH_PROPTITLE | PSH_NOAPPLYNOW;
    sheet.hwndParent = Owner;
    sheet.pszCaption = Adapter.Name;
    sheet.phpage = pages;
    hr = ui->AddPages(Owner, AddPage, (LPARAM)&sheet);
    if (FAILED(hr) || !sheet.nPages)
    {
        for (UINT i = 0; i < sheet.nPages; ++i)
            DestroyPropertySheetPage(pages[i]);
        return E_FAIL;
    }
    return PropertySheetW(&sheet) < 0 ? E_FAIL : S_OK;
}
}
