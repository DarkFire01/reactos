/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CNetConnectionManager class
 * COPYRIGHT:   Copyright 2008 Johannes Anderwald (johannes.anderwald@reactos.org)
 */

#include "precomp.h"
#include <cfgmgr32.h>
#include <regstr.h>

static const WCHAR ConnectionsKey[] =
    L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\";

VOID NormalizeOperStatus(MIB_IFROW *IfEntry, NETCON_PROPERTIES * Props);

/***************************************************************
 * INetConnection Interface
 */

HRESULT
WINAPI
CNetConnection::Initialize(
    _In_ PINetConnectionItem Item)
{
    m_dwAdapterIndex = Item->dwAdapterIndex;
    m_Props = Item->Props;
    m_Props.pszwName = NULL;
    m_Props.pszwDeviceName = NULL;
    if (FAILED(SHStrDupW(Item->Props.pszwName, &m_Props.pszwName)))
        return E_OUTOFMEMORY;
    return SHStrDupW(Item->Props.pszwDeviceName, &m_Props.pszwDeviceName);
}

CNetConnection::~CNetConnection()
{
    CoTaskMemFree(m_Props.pszwName);
    CoTaskMemFree(m_Props.pszwDeviceName);
}

static bool
ReadAdapterGuid(
    _In_ HDEVINFO Devices,
    _Inout_ SP_DEVINFO_DATA &Device,
    _Out_writes_(39) PWSTR Id)
{
    HKEY key = SetupDiOpenDevRegKey(Devices, &Device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE);
    if (key == INVALID_HANDLE_VALUE)
        return false;
    DWORD bytes = 39 * sizeof(*Id);
    LONG error = RegGetValueW(key, NULL, L"NetCfgInstanceId", RRF_RT_REG_SZ, NULL, Id, &bytes);
    RegCloseKey(key);
    GUID guid;
    return !error && Id[0] == L'{' && SUCCEEDED(IIDFromString(Id, &guid));
}

static bool
ProfileDisabled(
    _In_ HDEVINFO Devices,
    _Inout_ SP_DEVINFO_DATA &Device)
{
    HKEY key = SetupDiOpenDevRegKey(Devices, &Device, DICS_FLAG_CONFIGSPECIFIC, 0, DIREG_DEV, KEY_QUERY_VALUE);
    if (key == INVALID_HANDLE_VALUE)
        return false;
    DWORD flags = 0, bytes = sizeof(flags);
    LONG error = RegGetValueW(key, NULL, REGSTR_VAL_CSCONFIGFLAGS, RRF_RT_REG_DWORD, NULL, &flags, &bytes);
    RegCloseKey(key);
    return !error && (flags & CSCONFIGFLAG_DISABLED);
}

HRESULT
CNetConnection::SetEnabled(
    _In_ bool Enable)
{
    WCHAR target[39];
    if (!StringFromGUID2(m_Props.guidId, target, ARRAYSIZE(target)))
        return E_INVALIDARG;
    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, NULL, NULL, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    SP_DEVINFO_DATA device = {sizeof(device)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &device); ++i)
    {
        WCHAR id[39];
        if (!ReadAdapterGuid(devices, device, id) || lstrcmpiW(id, target))
            continue;

        SP_PROPCHANGE_PARAMS change = {};
        change.ClassInstallHeader.cbSize = sizeof(change.ClassInstallHeader);
        change.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
        change.Scope = DICS_FLAG_CONFIGSPECIFIC;
        change.StateChange = Enable ? DICS_ENABLE : DICS_DISABLE;
        if (!SetupDiSetClassInstallParamsW(devices, &device, &change.ClassInstallHeader, sizeof(change)) ||
            !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, devices, &device))
        {
            DWORD error = GetLastError();
            hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
            break;
        }
        m_Props.Status = Enable ? NCS_CONNECTING : NCS_HARDWARE_DISABLED;
        m_dwAdapterIndex = 0;
        SP_DEVINSTALL_PARAMS_W params = {sizeof(params)};
        hr = SetupDiGetDeviceInstallParamsW(devices, &device, &params) &&
             (params.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)) ? NETCFG_S_REBOOT : S_OK;
        break;
    }
    SetupDiDestroyDeviceInfoList(devices);
    return hr;
}

HRESULT
WINAPI
CNetConnection::Connect()
{
    return SetEnabled(true);
}

HRESULT
WINAPI
CNetConnection::Disconnect()
{
    return SetEnabled(false);
}

HRESULT
WINAPI
CNetConnection::Delete()
{
    return E_NOTIMPL;
}

HRESULT
WINAPI
CNetConnection::Duplicate(
    LPCWSTR pszwDuplicateName,
    INetConnection **ppCon)
{
    return E_NOTIMPL;
}

HRESULT
WINAPI
CNetConnection::GetProperties(
    _Outptr_ NETCON_PROPERTIES **Properties)
{
    if (!Properties)
        return E_POINTER;
    *Properties = NULL;
    NETCON_PROPERTIES *props = (NETCON_PROPERTIES *)CoTaskMemAlloc(sizeof(*props));
    if (!props)
        return E_OUTOFMEMORY;
    *props = m_Props;
    props->pszwName = NULL;
    props->pszwDeviceName = NULL;
    MIB_IFROW row = {};
    row.dwIndex = m_dwAdapterIndex;
    if (props->Status != NCS_HARDWARE_MALFUNCTION)
    {
        bool found = row.dwIndex && GetIfEntry(&row) == NO_ERROR;
        if (!found)
        {
            m_dwAdapterIndex = ConnectionIndex(m_Props.guidId);
            row.dwIndex = m_dwAdapterIndex;
            found = row.dwIndex && GetIfEntry(&row) == NO_ERROR;
        }
        if (found)
            NormalizeOperStatus(&row, props);
        else if (props->Status != NCS_HARDWARE_DISABLED)
        {
            HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, NULL, NULL, DIGCF_PRESENT);
            if (devices != INVALID_HANDLE_VALUE)
            {
                SP_DEVINFO_DATA device = {sizeof(device)};
                for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &device); ++i)
                {
                    WCHAR name[39];
                    GUID guid;
                    if (!ReadAdapterGuid(devices, device, name) || FAILED(IIDFromString(name, &guid)) ||
                        !IsEqualGUID(guid, m_Props.guidId))
                        continue;
                    if (ProfileDisabled(devices, device))
                        props->Status = NCS_HARDWARE_DISABLED;
                    break;
                }
                SetupDiDestroyDeviceInfoList(devices);
            }
        }
    }

    WCHAR path[160], id[39], name[256];
    StringFromGUID2(m_Props.guidId, id, ARRAYSIZE(id));
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s%s\\Connection", ConnectionsKey, id);
    DWORD size = sizeof(name), value;
    PCWSTR current = m_Props.pszwName;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Name", RRF_RT_REG_SZ, NULL, name, &size))
        current = name;
    if (FAILED(SHStrDupW(current, &props->pszwName)) ||
        FAILED(SHStrDupW(m_Props.pszwDeviceName, &props->pszwDeviceName)))
    {
        NcFreeNetconProperties(props);
        return E_OUTOFMEMORY;
    }
    size = sizeof(value);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"ShowIcon", RRF_RT_REG_DWORD, NULL, &value, &size) && value)
        props->dwCharacter |= NCCF_SHOW_ICON;
    size = sizeof(value);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"IpCheckingEnabled", RRF_RT_REG_DWORD, NULL, &value, &size) && value)
        props->dwCharacter |= NCCF_NOTIFY_DISCONNECTED;
    if (IsUserAdmin())
    {
        props->dwCharacter |= NCCF_ALLOW_RENAME;
        if (row.dwType == IF_TYPE_TUNNEL)
            props->dwCharacter |= NCCF_ALLOW_REMOVAL;
    }
    *Properties = props;
    return S_OK;
}

HRESULT
WINAPI
CNetConnection::GetUiObjectClassId(CLSID *pclsid)
{
    if (m_Props.MediaType == NCM_LAN)
    {
        CopyMemory(pclsid, &CLSID_LanConnectionUi, sizeof(CLSID));
        return S_OK;
    }

    return E_NOTIMPL;
}

HRESULT
WINAPI
CNetConnection::Rename(
    _In_z_ LPCWSTR Name)
{
    if (!NcIsValidConnectionName(Name) || lstrlenW(Name) > 255)
        return E_INVALIDARG;
    WCHAR path[160], id[39];
    StringFromGUID2(m_Props.guidId, id, ARRAYSIZE(id));
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s%s\\Connection", ConnectionsKey, id);
    CRegKey key;
    LONG error = key.Open(HKEY_LOCAL_MACHINE, path, KEY_SET_VALUE);
    if (error)
        return HRESULT_FROM_WIN32(error);
    CComHeapPtr<WCHAR> copy;
    if (FAILED(SHStrDupW(Name, &copy)))
        return E_OUTOFMEMORY;
    error = key.SetStringValue(L"Name", Name);
    if (error)
        return HRESULT_FROM_WIN32(error);
    CoTaskMemFree(m_Props.pszwName);
    m_Props.pszwName = copy.Detach();
    return S_OK;
}

HRESULT WINAPI CNetConnection_CreateInstance(PINetConnectionItem pItem, REFIID riid, LPVOID * ppv)
{
    return ShellObjectCreatorInit<CNetConnection>(pItem, riid, ppv);
}



CNetConnectionManager::CNetConnectionManager() :
    m_pHead(NULL),
    m_pCurrent(NULL)
{
}

HRESULT
WINAPI
CNetConnectionManager::EnumConnections(
    NETCONMGR_ENUM_FLAGS Flags,
    IEnumNetConnection **ppEnum)
{
    TRACE("EnumConnections\n");

    if (!ppEnum)
        return E_POINTER;

    if (Flags != NCME_DEFAULT)
        return E_FAIL;

    *ppEnum = static_cast<IEnumNetConnection*>(this);
    AddRef();
    return S_OK;
}

/***************************************************************
 * IEnumNetConnection Interface
 */

HRESULT
WINAPI
CNetConnectionManager::Next(
    ULONG celt,
    INetConnection **rgelt,
    ULONG *pceltFetched)
{
    HRESULT hr;

    if (!pceltFetched || !rgelt)
        return E_POINTER;
    *pceltFetched = 0;

    if (celt != 1)
        return E_FAIL;

    if (!m_pCurrent)
        return S_FALSE;

    hr = CNetConnection_CreateInstance(m_pCurrent, IID_PPV_ARG(INetConnection, rgelt));
    if (SUCCEEDED(hr))
    {
        *pceltFetched = 1;
        m_pCurrent = m_pCurrent->Next;
    }

    return hr;
}

HRESULT
WINAPI
CNetConnectionManager::Skip(ULONG celt)
{
    while (m_pCurrent && celt-- > 0)
        m_pCurrent = m_pCurrent->Next;

    if (celt)
       return S_FALSE;
    else
       return S_OK;

}

HRESULT
WINAPI
CNetConnectionManager::Reset()
{
    m_pCurrent = m_pHead;
    return S_OK;
}

HRESULT
WINAPI
CNetConnectionManager::Clone(IEnumNetConnection **ppenum)
{
    return E_NOTIMPL;
}

BOOL
GetAdapterIndexFromNetCfgInstanceId(PIP_ADAPTER_INFO pAdapterInfo, LPWSTR szNetCfg, PDWORD pIndex)
{
    WCHAR szBuffer[50];
    IP_ADAPTER_INFO * pCurrentAdapter;

    pCurrentAdapter = pAdapterInfo;
    while (pCurrentAdapter)
    {
        szBuffer[0] = L'\0';
        if (MultiByteToWideChar(CP_ACP, 0, pCurrentAdapter->AdapterName, -1, szBuffer, sizeof(szBuffer)/sizeof(szBuffer[0])))
        {
            szBuffer[(sizeof(szBuffer)/sizeof(WCHAR))-1] = L'\0';
        }
        if (!_wcsicmp(szBuffer, szNetCfg))
        {
            *pIndex = pCurrentAdapter->Index;
            return TRUE;
        }
        pCurrentAdapter = pCurrentAdapter->Next;
    }
    return FALSE;
}

VOID
NormalizeOperStatus(
    MIB_IFROW *IfEntry,
    NETCON_PROPERTIES    * Props)
{
    switch (IfEntry->dwOperStatus)
    {
        case MIB_IF_OPER_STATUS_NON_OPERATIONAL:
            if (Props->Status != NCS_HARDWARE_DISABLED)
                Props->Status = NCS_DISCONNECTED;
            break;
        case MIB_IF_OPER_STATUS_UNREACHABLE:
            Props->Status = NCS_DISCONNECTED;
            break;
        case MIB_IF_OPER_STATUS_DISCONNECTED:
            Props->Status = NCS_MEDIA_DISCONNECTED;
            break;
        case MIB_IF_OPER_STATUS_CONNECTING:
            Props->Status = NCS_CONNECTING;
            break;
        case MIB_IF_OPER_STATUS_CONNECTED:
            Props->Status = NCS_CONNECTED;
            break;
        case MIB_IF_OPER_STATUS_OPERATIONAL:
            Props->Status = NCS_CONNECTED;
            break;
        default:
            break;
    }
}

CNetConnectionManager::~CNetConnectionManager()
{
    while (m_pHead)
    {
        INetConnectionItem *item = m_pHead;
        m_pHead = item->Next;
        CoTaskMemFree(item->Props.pszwName);
        CoTaskMemFree(item->Props.pszwDeviceName);
        CoTaskMemFree(item);
    }
}

static HRESULT
ReadAdapterTable(
    _Inout_ CComHeapPtr<IP_ADAPTER_INFO> &Adapters)
{
    ULONG bytes = 0;
    DWORD error = GetAdaptersInfo(NULL, &bytes);
    for (int i = 0; i < 3 && error == ERROR_BUFFER_OVERFLOW; ++i)
    {
        Adapters.Free();
        if (!Adapters.AllocateBytes(bytes))
            return E_OUTOFMEMORY;
        error = GetAdaptersInfo(Adapters, &bytes);
    }
    if (error != NO_ERROR)
        Adapters.Free();
    return HRESULT_FROM_WIN32(error);
}

DWORD
ConnectionIndex(
    _In_ REFGUID Id)
{
    CComHeapPtr<IP_ADAPTER_INFO> adapters;
    WCHAR name[39];
    DWORD index = 0;
    if (StringFromGUID2(Id, name, ARRAYSIZE(name)) && SUCCEEDED(ReadAdapterTable(adapters)))
        GetAdapterIndexFromNetCfgInstanceId(adapters, name, &index);
    return index;
}

HRESULT
CNetConnectionManager::FinalConstruct()
{
    DWORD bytes;
    CComHeapPtr<IP_ADAPTER_INFO> adapters;
    if (ReadAdapterTable(adapters) == E_OUTOFMEMORY)
        return E_OUTOFMEMORY;

    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, NULL, NULL, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    HRESULT hr = S_OK;
    INetConnectionItem **tail = &m_pHead;
    SP_DEVINFO_DATA device = {sizeof(device)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &device); ++i)
    {
        WCHAR id[39], path[160], name[256], description[256];
        if (!ReadAdapterGuid(devices, device, id))
            continue;
        StringCchPrintfW(path, ARRAYSIZE(path), L"%s%s\\Connection", ConnectionsKey, id);
        bytes = sizeof(name);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Name", RRF_RT_REG_SZ, NULL, name, &bytes) || !name[0])
            continue;
        if (!SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_DEVICEDESC, NULL,
                                               (PBYTE)description, sizeof(description), NULL))
            StringCchCopyW(description, ARRAYSIZE(description), name);

        INetConnectionItem *item = (INetConnectionItem *)CoTaskMemAlloc(sizeof(*item));
        if (!item)
        {
            hr = E_OUTOFMEMORY;
            break;
        }
        ZeroMemory(item, sizeof(*item));
        *tail = item;
        tail = &item->Next;
        NETCON_PROPERTIES &props = item->Props;
        IIDFromString(id, &props.guidId);
        if (FAILED(SHStrDupW(name, &props.pszwName)) || FAILED(SHStrDupW(description, &props.pszwDeviceName)))
        {
            hr = E_OUTOFMEMORY;
            break;
        }
        props.MediaType = NCM_LAN;
        props.Status = NCS_DISCONNECTED;
        ULONG status, problem;
        if (ProfileDisabled(devices, device))
            props.Status = NCS_HARDWARE_DISABLED;
        else if (CM_Get_DevNode_Status(&status, &problem, device.DevInst, 0) == CR_SUCCESS && (status & DN_HAS_PROBLEM))
            props.Status = problem == CM_PROB_DISABLED ? NCS_HARDWARE_DISABLED : NCS_HARDWARE_MALFUNCTION;
        if (adapters)
            GetAdapterIndexFromNetCfgInstanceId(adapters, id, &item->dwAdapterIndex);
    }
    SetupDiDestroyDeviceInfoList(devices);
    m_pCurrent = m_pHead;
    return hr;
}

HRESULT WINAPI CNetConnectionManager_CreateInstance(REFIID riid, LPVOID * ppv)
{
#if USE_CUSTOM_CONMGR
    return ShellObjectCreator<CNetConnectionManager>(riid, ppv);
#else
    return CoCreateInstance(CLSID_ConnectionManager, NULL, CLSCTX_ALL, riid, ppv);
#endif
}
