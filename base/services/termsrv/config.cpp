/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Listener configuration, machine policy and protocol settings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* The listener type every RDP listener has unless WinStations says otherwise */
#define TS_LISTENER_TYPE_DEFAULT    1

/* FUNCTIONS ****************************************************************/

DWORD
TsRegReadDword(
    _In_ HKEY Root,
    _In_ PCWSTR SubKey,
    _In_ PCWSTR Name,
    _In_ DWORD Default)
{
    DWORD Value, Size = sizeof(Value), Type;
    HKEY Key;
    LONG Error;

    if (RegOpenKeyExW(Root, SubKey, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return Default;

    Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Value, &Size);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS || Type != REG_DWORD || Size != sizeof(Value))
        return Default;

    return Value;
}

BOOL
TsRegReadString(
    _In_ HKEY Root,
    _In_ PCWSTR SubKey,
    _In_ PCWSTR Name,
    _Out_writes_(Count) PWSTR Buffer,
    _In_ DWORD Count)
{
    DWORD Size = Count * sizeof(WCHAR), Type;
    HKEY Key;
    LONG Error;

    Buffer[0] = UNICODE_NULL;

    if (RegOpenKeyExW(Root, SubKey, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;

    Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Buffer, &Size);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS || (Type != REG_SZ && Type != REG_EXPAND_SZ))
    {
        Buffer[0] = UNICODE_NULL;
        return FALSE;
    }

    Buffer[Count - 1] = UNICODE_NULL;
    if (Size / sizeof(WCHAR) < Count)
        Buffer[Size / sizeof(WCHAR)] = UNICODE_NULL;

    return TRUE;
}

/* A machine policy value, present only when group policy set it */
BOOL
TsPolicyDword(
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    DWORD Size = sizeof(*Value), Type;
    HKEY Key;
    LONG Error;

    *Value = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, TS_KEY_POLICY, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;

    Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Value, &Size);
    RegCloseKey(Key);

    return Error == ERROR_SUCCESS && Type == REG_DWORD;
}

DWORD
TsListenerDword(
    _In_ PCWSTR Listener,
    _In_ PCWSTR Name,
    _In_ DWORD Default)
{
    WCHAR Path[MAX_PATH];

    if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_WINSTATIONS, Listener)))
        return Default;

    return TsRegReadDword(HKEY_LOCAL_MACHINE, Path, Name, Default);
}

/**
 * @brief
 * True when some terminal type of this listener type has a connection
 * handler that takes connections.
 */
static
BOOL
TsListenerTypeEnabled(
    _In_ DWORD ListenerType)
{
    WCHAR Guid[64], Path[MAX_PATH];
    DWORD Index, Length;
    BOOL Enabled = FALSE;
    HKEY Types;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, TS_KEY_TERMINAL_TYPES, 0, KEY_ENUMERATE_SUB_KEYS, &Types) != ERROR_SUCCESS)
        return FALSE;

    for (Index = 0; !Enabled; Index++)
    {
        Length = ARRAYSIZE(Guid);
        if (RegEnumKeyExW(Types, Index, Guid, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_TERMINAL_TYPES, Guid);
        if (TsRegReadDword(HKEY_LOCAL_MACHINE, Path, L"ListenerType", TS_LISTENER_TYPE_DEFAULT) != ListenerType)
            continue;

        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_CONN_HANDLERS, Guid);
        Enabled = TsRegReadDword(HKEY_LOCAL_MACHINE, Path, L"fAcceptConnection", 0) == 1;
    }

    RegCloseKey(Types);
    return Enabled;
}

/**
 * @brief
 * Decides whether a listener listens. The listener and its type have to be
 * enabled, then the policy fDenyTSConnections wins over the one of
 * Terminal Server. With neither set, nobody may connect.
 */
BOOL
TsShouldListen(
    _In_ PCWSTR Listener)
{
    DWORD ListenerType, Deny;

    if (!TsListenerDword(Listener, L"fEnableWinStation", 1))
        return FALSE;

    ListenerType = TsListenerDword(Listener, L"ListenerType", TS_LISTENER_TYPE_DEFAULT);
    if (!TsListenerTypeEnabled(ListenerType))
        return FALSE;

    if (TsPolicyDword(L"fDenyTSConnections", &Deny))
        return Deny == 0;

    /* Only the regular listener type follows the Terminal Server switch */
    if (ListenerType != TS_LISTENER_TYPE_DEFAULT)
        return TRUE;

    return TsRegReadDword(HKEY_LOCAL_MACHINE, TS_KEY_TERMINAL_SERVER, L"fDenyTSConnections", 1) == 0;
}

/**
 * @brief
 * The COM class of the protocol of a listener. It is LoadableProtocol_Object
 * of the listener, else the one of the winstation driver it names.
 */
HRESULT
TsGetProtocolClsid(
    _In_ PCWSTR Listener,
    _Out_ CLSID *Clsid)
{
    WCHAR Path[MAX_PATH], Value[64], Driver[64];

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_WINSTATIONS, Listener);
    if (!TsRegReadString(HKEY_LOCAL_MACHINE, Path, L"LoadableProtocol_Object", Value, ARRAYSIZE(Value)) || !Value[0])
    {
        if (!TsRegReadString(HKEY_LOCAL_MACHINE, Path, L"WdDLL", Driver, ARRAYSIZE(Driver)) || !Driver[0])
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_WDS, Driver);
        if (!TsRegReadString(HKEY_LOCAL_MACHINE, Path, L"LoadableProtocol_Object", Value, ARRAYSIZE(Value)) || !Value[0])
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    return CLSIDFromString(Value, Clsid);
}

BOOL
TsSingleSessionPerUser(VOID)
{
    DWORD Value;

    if (TsPolicyDword(L"fSingleSessionPerUser", &Value))
        return Value != 0;

    return TsRegReadDword(HKEY_LOCAL_MACHINE, TS_KEY_TERMINAL_SERVER, L"fSingleSessionPerUser", 1) != 0;
}

static
VOID
TsPolicySetting(
    _In_ PCWSTR Name,
    _Out_ PWRDS_SETTING_STATUS Status,
    _Out_ PULONG Value)
{
    DWORD Data;

    if (TsPolicyDword(Name, &Data))
    {
        *Status = WRDS_SETTING_STATUS_ENABLED;
        *Value = Data;
    }
    else
    {
        *Status = WRDS_SETTING_STATUS_NOTCONFIGURED;
        *Value = 0;
    }
}

/* The machine group policy as the protocol gets it */
VOID
TsFillMachineSettings(
    _Out_ PWRDS_SETTINGS Settings)
{
    PWRDS_SETTINGS_1 Level1 = &Settings->WRdsSetting.WRdsSettings1;
    DWORD Data;

    ZeroMemory(Settings, sizeof(*Settings));
    Settings->WRdsSettingType = WRDS_SETTING_TYPE_MACHINE;
    Settings->WRdsSettingLevel = WRDS_SETTING_LEVEL_1;

    TsPolicySetting(L"fDisableClip", &Level1->WRdsDisableClipStatus, &Level1->WRdsDisableClipValue);
    TsPolicySetting(L"fDisableLPT", &Level1->WRdsDisableLPTStatus, &Level1->WRdsDisableLPTValue);
    TsPolicySetting(L"fDisableCcm", &Level1->WRdsDisableCcmStatus, &Level1->WRdsDisableCcmValue);
    TsPolicySetting(L"fDisableCdm", &Level1->WRdsDisableCdmStatus, &Level1->WRdsDisableCdmValue);
    TsPolicySetting(L"fDisableCpm", &Level1->WRdsDisableCpmStatus, &Level1->WRdsDisableCpmValue);
    TsPolicySetting(L"fDisablePNPRedir", &Level1->WRdsDisablePnpStatus, &Level1->WRdsDisablePnpValue);
    TsPolicySetting(L"MinEncryptionLevel", &Level1->WRdsEncryptionLevelStatus, &Level1->WRdsEncryptionValue);
    TsPolicySetting(L"ColorDepth", &Level1->WRdsColorDepthStatus, &Level1->WRdsColorDepthValue);
    TsPolicySetting(L"fDisableAutoReconnect",
                    &Level1->WRdsDisableAutoReconnecetStatus,
                    &Level1->WRdsDisableAutoReconnecetValue);
    TsPolicySetting(L"fDisableEncryption",
                    &Level1->WRdsDisableEncryptionStatus,
                    &Level1->WRdsDisableEncryptionValue);
    TsPolicySetting(L"fResetBroken", &Level1->WRdsResetBrokenStatus, &Level1->WRdsResetBrokenValue);
    TsPolicySetting(L"MaxIdleTime", &Level1->WRdsMaxIdleTimeStatus, &Level1->WRdsMaxIdleTimeValue);
    TsPolicySetting(L"MaxDisconnectionTime",
                    &Level1->WRdsMaxDisconnectTimeStatus,
                    &Level1->WRdsMaxDisconnectTimeValue);
    TsPolicySetting(L"MaxConnectionTime", &Level1->WRdsMaxConnectTimeStatus, &Level1->WRdsMaxConnectTimeValue);

    if (TsPolicyDword(L"KeepAliveEnable", &Data))
    {
        Level1->WRdsKeepAliveStatus = WRDS_SETTING_STATUS_ENABLED;
        Level1->WRdsKeepAliveStartValue = Data != 0;
        TsPolicyDword(L"KeepAliveInterval", &Data);
        Level1->WRdsKeepAliveIntervalValue = Data;
    }
    else
    {
        Level1->WRdsKeepAliveStatus = WRDS_SETTING_STATUS_NOTCONFIGURED;
    }
}

/* Policy that is set beats what the client asked for */
VOID
TsMergeConnectionSettings(
    _In_ PWRDS_SETTINGS Settings,
    _Inout_ PWRDS_CONNECTION_SETTINGS_1 Connection)
{
    PWRDS_SETTINGS_1 Level1 = &Settings->WRdsSetting.WRdsSettings1;

    if (Level1->WRdsDisableClipStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableClip = Level1->WRdsDisableClipValue != 0;
    if (Level1->WRdsDisableLPTStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableLPT = Level1->WRdsDisableLPTValue != 0;
    if (Level1->WRdsDisableCcmStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableCcm = Level1->WRdsDisableCcmValue != 0;
    if (Level1->WRdsDisableCdmStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableCdm = Level1->WRdsDisableCdmValue != 0;
    if (Level1->WRdsDisableCpmStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableCpm = Level1->WRdsDisableCpmValue != 0;
    if (Level1->WRdsDisablePnpStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisablePNP = Level1->WRdsDisablePnpValue != 0;
    if (Level1->WRdsEncryptionLevelStatus == WRDS_SETTING_STATUS_ENABLED &&
        Connection->EncryptionLevel < Level1->WRdsEncryptionValue)
    {
        Connection->EncryptionLevel = (BYTE)Level1->WRdsEncryptionValue;
    }
    if (Level1->WRdsDisableAutoReconnecetStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableAutoReconnect = Level1->WRdsDisableAutoReconnecetValue != 0;
    if (Level1->WRdsDisableEncryptionStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fDisableEncryption = Level1->WRdsDisableEncryptionValue != 0;
    if (Level1->WRdsResetBrokenStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->fResetBroken = Level1->WRdsResetBrokenValue != 0;
    if (Level1->WRdsMaxIdleTimeStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->MaxIdleTime = Level1->WRdsMaxIdleTimeValue;
    if (Level1->WRdsMaxDisconnectTimeStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->MaxDisconnectionTime = Level1->WRdsMaxDisconnectTimeValue;
    if (Level1->WRdsMaxConnectTimeStatus == WRDS_SETTING_STATUS_ENABLED)
        Connection->MaxConnectionTime = Level1->WRdsMaxConnectTimeValue;
}

/* IWRdsProtocolSettings the protocol gets from Initialize */
class CTsSettings : public IWRdsProtocolSettings
{
public:
    STDMETHODIMP
    QueryInterface(
        REFIID Riid,
        void **Object)
    {
        if (!Object)
            return E_POINTER;

        if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IWRdsProtocolSettings))
        {
            *Object = static_cast<IWRdsProtocolSettings *>(this);
            return S_OK;
        }

        *Object = NULL;
        return E_NOINTERFACE;
    }

    /* One static object lives as long as the service */
    STDMETHODIMP_(ULONG)
    AddRef()
    {
        return 2;
    }

    STDMETHODIMP_(ULONG)
    Release()
    {
        return 1;
    }

    STDMETHODIMP
    GetSettings(
        WRDS_SETTING_TYPE WRdsSettingType,
        WRDS_SETTING_LEVEL WRdsSettingLevel,
        PWRDS_SETTINGS pWRdsSettings)
    {
        if (!pWRdsSettings)
            return E_POINTER;

        if (WRdsSettingLevel != WRDS_SETTING_LEVEL_1)
            return E_INVALIDARG;

        /* Only machine policy is kept here */
        if (WRdsSettingType != WRDS_SETTING_TYPE_MACHINE)
            return E_NOTIMPL;

        TsFillMachineSettings(pWRdsSettings);
        return S_OK;
    }

    STDMETHODIMP
    MergeSettings(
        PWRDS_SETTINGS pWRdsSettings,
        WRDS_CONNECTION_SETTING_LEVEL WRdsConnectionSettingLevel,
        PWRDS_CONNECTION_SETTINGS pWRdsConnectionSettings)
    {
        if (!pWRdsSettings || !pWRdsConnectionSettings)
            return E_POINTER;

        if (WRdsConnectionSettingLevel != WRDS_CONNECTION_SETTING_LEVEL_1 ||
            pWRdsConnectionSettings->WRdsConnectionSettingLevel != WRDS_CONNECTION_SETTING_LEVEL_1)
        {
            return E_INVALIDARG;
        }

        TsMergeConnectionSettings(pWRdsSettings,
                                  &pWRdsConnectionSettings->WRdsConnectionSetting.WRdsConnectionSettings1);
        return S_OK;
    }
};

static CTsSettings TsSettings;

IWRdsProtocolSettings *
TsGetSettingsObject(VOID)
{
    return &TsSettings;
}
