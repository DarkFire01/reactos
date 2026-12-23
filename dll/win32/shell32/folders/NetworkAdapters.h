#pragma once

namespace Panel
{
struct NetworkAdapter
{
    WCHAR Id[39], Name[256], Device[256], Ssid[33];
    WCHAR Address[16], Mask[16], Gateway[16], Dns[16], Mac[32];
    DWORD Index, Signal, Problem;
    bool Present, Disabled, Wireless, Linked, Dhcp;

    bool HasAddress() const { return Linked && Address[0] && wcsncmp(Address, L"169.254.", 8); }
    bool HasRoute() const { return HasAddress() && Gateway[0]; }
    PCWSTR State() const;
};

struct NetworkList
{
    CSimpleArray<NetworkAdapter> Items;
    DWORD Error;
    LONG References, Complete;

    void Release();
    bool Equal(_In_ const NetworkList &Other) const;
    static NetworkList *Start();
};

HRESULT ChangeDeviceState(_In_ const NetworkAdapter &Adapter);
HRESULT EditConnection(_In_ HWND Owner, _In_ const NetworkAdapter &Adapter, _In_opt_z_ PCWSTR NewName);
void ReadTraffic(_In_ const NetworkAdapter &Adapter, _Out_writes_(128) PWSTR Speed,
                 _Out_writes_(128) PWSTR Outgoing, _Out_writes_(128) PWSTR Incoming);
}
