/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared definitions of the Remote Connection Manager (TermService)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _TERMSRV_H_
#define _TERMSRV_H_

#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <winuser.h>
#include <objbase.h>
#include <sddl.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <strsafe.h>
#include <rpc.h>
#include <rpcndr.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>

#undef WIN32_NO_STATUS
#include <ntstatus.h>

#include <svc.h>
#include <wtsprotocol.h>
#include <rdpprotocol.h>
#include <winsta_undoc.h>

#include "termsrv_s.h"
#include "tssession.h"

/* Registry locations the connection manager reads */
#define TS_KEY_TERMINAL_SERVER  L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server"
#define TS_KEY_WINSTATIONS      TS_KEY_TERMINAL_SERVER L"\\WinStations"
#define TS_KEY_WDS              TS_KEY_TERMINAL_SERVER L"\\Wds"
#define TS_KEY_TERMINAL_TYPES   TS_KEY_TERMINAL_SERVER L"\\TerminalTypes"
#define TS_KEY_CONN_HANDLERS    TS_KEY_TERMINAL_SERVER L"\\ConnectionHandler"
#define TS_KEY_POLICY           L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Terminal Services"

/* How long Accept waits for the protocol to say the connection is ready */
#define TS_READY_TIMEOUT        300000

/* How long a new session may take to come up */
#define TS_SESSION_TIMEOUT      120000

/* Listener ids start here, below them are session ids */
#define TS_LISTENER_ID_BASE     65536

/* How long the indirect display driver of a new connect may take to come up */
#define TS_DISPLAY_START_TIMEOUT    60000

/* How long a closing terminal waits for its display driver to unload */
#define TS_DISPLAY_UNLOAD_TIMEOUT   600000

/* Longest indirect display interface path termsrv keeps */
#define TS_DISPLAY_INTERFACE_LENGTH 1024

/* Disconnect reasons of a session whose display or its driver failed */
#define TS_DISCONNECT_DISPLAY_START_TIMEOUT     15
#define TS_DISCONNECT_DISPLAY_PROBLEM           17
#define TS_DISCONNECT_DISPLAY_OPEN_FAILED       18
#define TS_DISCONNECT_CONNECT_NOTIFY_FAILED     19

/* Error info codes the client shows as the disconnect reason, MS-RDPBCGR 2.2.5.1.1 */
#define ERRINFO_NONE                                0x0000
#define ERRINFO_RPC_INITIATED_DISCONNECT            0x0001
#define ERRINFO_OUT_OF_MEMORY                       0x0006
#define ERRINFO_RPC_INITIATED_DISCONNECT_BYUSER     0x000B
#define ERRINFO_SERVER_SHUTDOWN                     0x0019
#define ERRINFO_LICENSE_INTERNAL                    0x0100
#define ERRINFO_LICENSE_NO_LICENSE_SERVER           0x0101
#define ERRINFO_LICENSE_NO_LICENSE                  0x0102
#define ERRINFO_LICENSE_BAD_CLIENT_MSG              0x0103
#define ERRINFO_LICENSE_HWID_DOESNT_MATCH_LICENSE   0x0104
#define ERRINFO_LICENSE_BAD_CLIENT_LICENSE          0x0105
#define ERRINFO_LICENSE_CANT_FINISH_PROTOCOL        0x0106
#define ERRINFO_LICENSE_CLIENT_ENDED_PROTOCOL       0x0107
#define ERRINFO_LICENSE_CANT_UPGRADE_LICENSE        0x0109

/* Value ProtocolComplete gets for a client that is licensed */
#define TS_LICENSE_COMPLETE_VALID   1

/* Steps of the licensing exchange between the policy and the protocol */
typedef enum _TS_LICENSE_STATE
{
    TsLicenseInvalid = -1,
    TsLicenseBegin = 1,
    TsLicenseQueryCapabilities = 2,
    TsLicenseCapabilitiesObtained = 3,
    TsLicenseSendLicense = 4,
    TsLicenseLicenseSent = 5,
    TsLicenseRequestLicense = 6,
    TsLicenseLicenseObtained = 7,
    TsLicenseComplete = 8
} TS_LICENSE_STATE;

typedef struct _TS_LICENSE_EXCHANGE
{
    TS_LICENSE_STATE State;
    PBYTE ClientData;
    ULONG ClientDataSize;
    PBYTE Response;
    ULONG ResponseSize;
    ULONG ClientError;
} TS_LICENSE_EXCHANGE, *PTS_LICENSE_EXCHANGE;

class CTsListener;
class CTsConnection;
class CTsDisplayDevice;

/* service.cpp */
extern HANDLE TsStopEvent;

VOID
TsStartDependentServices(VOID);

/* config.cpp */
DWORD
TsRegReadDword(
    _In_ HKEY Root,
    _In_ PCWSTR SubKey,
    _In_ PCWSTR Name,
    _In_ DWORD Default);

BOOL
TsRegReadString(
    _In_ HKEY Root,
    _In_ PCWSTR SubKey,
    _In_ PCWSTR Name,
    _Out_writes_(Count) PWSTR Buffer,
    _In_ DWORD Count);

BOOL
TsPolicyDword(
    _In_ PCWSTR Name,
    _Out_ PDWORD Value);

DWORD
TsListenerDword(
    _In_ PCWSTR Listener,
    _In_ PCWSTR Name,
    _In_ DWORD Default);

BOOL
TsShouldListen(
    _In_ PCWSTR Listener);

HRESULT
TsGetProtocolClsid(
    _In_ PCWSTR Listener,
    _Out_ CLSID *Clsid);

BOOL
TsSingleSessionPerUser(VOID);

VOID
TsFillMachineSettings(
    _Out_ PWRDS_SETTINGS Settings);

VOID
TsMergeConnectionSettings(
    _In_ PWRDS_SETTINGS Settings,
    _Inout_ PWRDS_CONNECTION_SETTINGS_1 Connection);

IWRdsProtocolSettings *
TsGetSettingsObject(VOID);

/* license.cpp */
HRESULT
TsLicenseStep(
    _Inout_ PTS_LICENSE_EXCHANGE Exchange);

TS_LICENSE_STATE
TsLicenseNextState(
    _In_ TS_LICENSE_STATE State);

VOID
TsLicenseFreeExchange(
    _Inout_ PTS_LICENSE_EXCHANGE Exchange);

/* rcm.cpp */
VOID
TsRcmInitialize(VOID);

VOID
TsRcmUninitialize(VOID);

HRESULT
TsRcmStart(VOID);

VOID
TsRcmDisableListeners(VOID);

VOID
TsRcmStop(VOID);

VOID
TsRcmRefreshListeners(VOID);

VOID
TsRcmNotifySettingsChange(VOID);

HRESULT
TsRcmCopyListeners(
    _Out_ PLISTENERENUM *Listeners,
    _Out_ PULONG Count);

CTsListener *
TsRcmFindListener(
    _In_ PCWSTR Name);

HRESULT
TsRcmStartListener(
    _In_ CTsListener *Listener);

HRESULT
TsRcmStopListener(
    _In_ CTsListener *Listener);

VOID
TsRcmAddConnection(
    _In_ CTsConnection *Connection);

VOID
TsRcmRemoveConnection(
    _In_ CTsConnection *Connection);

CTsConnection *
TsRcmFindConnection(
    _In_ ULONG SessionId);

/* lsmlink.cpp */
VOID
TsLsmSetManager(
    _In_opt_ ILsmSessionManager *Manager);

HRESULT
TsLsmGetManager(
    _Out_ ILsmSessionManager **Manager);

HRESULT
TsLsmCreateSession(
    _Out_ ILsmSession **Session);

HRESULT
TsLsmFindUserSession(
    _In_ PCWSTR UserName,
    _In_ PCWSTR Domain,
    _Out_ ILsmSession **Session);

HRESULT
TsLsmDisconnectSession(
    _In_ ULONG SessionId,
    _In_ ULONG Reason);

/* conmgr.cpp */
HRESULT
TsConMgrRegister(VOID);

VOID
TsConMgrRevoke(VOID);

BOOL
TsCallerIsSystem(VOID);

/* protocol.cpp */
VOID
TsReadSslInfo(
    _In_ PCWSTR Listener,
    _Out_ PRDP_SSL_INFO SslInfo,
    _Inout_ PBYTE MinEncryptionLevel);

VOID
TsReadMonitorConfig(
    _In_ PCWSTR Listener,
    _Out_writes_bytes_(RDP_CONNECTION_KEY_SIZE) PBYTE Config);

VOID
TsBuildPolicyData(
    _In_ PCWSTR Listener,
    _In_ BYTE MinEncryptionLevel,
    _Out_ PWTS_POLICY_DATA Policy);

BYTE
TsMinEncryptionLevel(
    _In_ PCWSTR Listener);

BOOL
TsLoadListenerSecurity(
    _In_ PCWSTR Listener,
    _Out_ PSECURITY_DESCRIPTOR *Descriptor,
    _Out_ PULONG Size);

BOOL
TsIsSessionDirectoryRedirector(VOID);

BOOL
TsIsWddmMode(VOID);

/* display.cpp */
VOID
TsDisplayMonitorInitialize(VOID);

VOID
TsDisplayMonitorShutdown(VOID);

HRESULT
TsDisplayDeviceStart(
    _In_ CTsConnection *Host,
    _In_ PCWSTR InstanceId,
    _In_ ULONG SessionId,
    _In_ const LUID *TerminalLuid,
    _Outptr_ CTsDisplayDevice **Device);

VOID
TsDisplayDeviceWaitForUnload(
    _In_ CTsDisplayDevice *Device);

VOID
TsDisplayDeviceTerminate(
    _In_ CTsDisplayDevice *Device);

VOID
TsDisplayDeviceRelease(
    _In_ CTsDisplayDevice *Device);

/* rpcserver.cpp */
DWORD
TsRpcStart(VOID);

VOID
TsRpcStop(VOID);

/* A listener of WinStations, one per configured protocol stack */
class CTsListener : public IWRdsProtocolListenerCallback
{
public:
    LIST_ENTRY Entry;
    WCHAR Name[WINSTATIONNAME_LENGTH + 1];
    CLSID ProtocolClsid;
    ULONG Id;
    IWRdsProtocolListener *Listener;
    BOOL Listening;
    LONG Connections;
    PSECURITY_DESCRIPTOR Security;
    ULONG SecuritySize;

    CTsListener();
    virtual ~CTsListener();

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID Riid, void **Object);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* IWRdsProtocolListenerCallback */
    STDMETHODIMP OnConnected(
        IWRdsProtocolConnection *pConnection,
        PWRDS_CONNECTION_SETTINGS pWRdsConnectionSettings,
        IWRdsProtocolConnectionCallback **pCallback);

private:
    LONG m_Ref;
};

/* An incoming connection and the remote terminal made from it */
class CTsConnection : public IWRdsProtocolConnectionCallback, public IRcmTerminal
{
public:
    LIST_ENTRY Entry;
    ULONG ConnectionId;
    LONG SessionId;
    GUID SessionGuid;
    WCHAR TerminalName[WINSTATIONNAME_LENGTH + 1];
    WRDS_CLIENT_DATA ClientData;
    BOOL HaveClientData;

    CTsConnection(
        _In_ CTsListener *Listener,
        _In_ IWRdsProtocolConnection *Connection,
        _In_opt_ PWRDS_CONNECTION_SETTINGS Settings);
    virtual ~CTsConnection();

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID Riid, void **Object);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* IWRdsProtocolConnectionCallback */
    STDMETHODIMP OnReady();
    STDMETHODIMP BrokenConnection(ULONG Reason, ULONG Source);
    STDMETHODIMP StopScreenUpdates();
    STDMETHODIMP RedrawWindow(WRDS_SMALL_RECT *Rect);
    STDMETHODIMP GetConnectionId(ULONG *pConnectionId);

    /* IRcmTerminal */
    STDMETHODIMP DoConnect(LONG Target, LSM_TERMINAL_CONNECT *Connect);
    STDMETHODIMP DoDisconnect(LONG Target, ULONG Reason);
    STDMETHODIMP LoggedOnCompleted(LONG Target, const WCHAR *UserName, const WCHAR *Domain);

    HRESULT StartAccept();
    HRESULT GetLastInputTime(_Out_ PULONG64 LastInputTime);
    HRESULT GetProtocolStatus(_Out_ PWRDS_PROTOCOL_STATUS Status);
    VOID PrepareDisconnect(_In_ ULONG Reason);
    VOID FinishDisconnect();
    VOID DisconnectSession(_In_ ULONG Reason);
    VOID SetErrorInfo(_In_ ULONG ErrorInfo);
    HRESULT OnDisplayDeviceArrival(_In_ PCWSTR Interface, _In_ ULONG Target);
    HRESULT OnDisplayDeviceRemoval(_In_ ULONG Target);

private:
    LONG m_Ref;
    CRITICAL_SECTION m_Lock;
    CTsListener *m_Listener;
    IWRdsProtocolConnection *m_Protocol;
    IWRdsConnectionRdp *m_Rdp;
    ILsmSession *m_Session;
    PWRDS_CONNECTION_SETTINGS m_Settings;
    HANDLE m_ReadyEvent;
    BOOL m_Broken;
    BOOL m_Closed;
    BOOL m_Attached;
    BOOL m_Prepared;
    ULONG m_ErrorInfo;
    BOOL m_LogonPending;
    WCHAR m_LogonUser[USERNAME_LENGTH + 1];
    WCHAR m_LogonDomain[DOMAIN_LENGTH + 1];
    HANDLE m_Keyboard;
    HANDLE m_Mouse;
    HANDLE m_Beep;
    HANDLE m_Video;

    /* Indirect display of the session and what the protocol was told about its driver */
    IWRdsWddmIddProps *m_IddProps;
    IWRdsWddmIddProps1 *m_IddProps1;
    CTsDisplayDevice *m_Display;
    CRITICAL_SECTION m_SyncLock;
    ULONG m_SyncSession;
    ULONG m_SyncFlags;
    WCHAR m_DisplayInterface[TS_DISPLAY_INTERFACE_LENGTH];

    static DWORD WINAPI AcceptWorker(_In_ PVOID Context);
    static DWORD WINAPI BrokenWorker(_In_ PVOID Context);
    HRESULT Accept();
    HRESULT PrepareProtocol();
    HRESULT RunLicensing();
    HRESULT FindReconnectTarget(_Out_ ILsmSession **Session);
    HRESULT AttachTerminal(_In_ ILsmSession *Session);
    HRESULT PrepareDisplayDevice(_In_ ULONG Target, _Inout_ LSM_TERMINAL_CONNECT *Connect);
    HRESULT NotifyLogon(_In_ LONG Target, _In_ PCWSTR UserName, _In_ PCWSTR Domain);
    HRESULT SyncDriverLoad(_In_ ULONG Target, _In_ ULONG Event);
    HRESULT DeliverDriverLoad(_In_ ULONG Target);
    VOID StopDisplayDevice(_In_ BOOL WaitForUnload);
    VOID ReleaseChannels();
    VOID Close();
};

#endif /* _TERMSRV_H_ */
