/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     rdpcorets.dll private header: WRDS protocol provider for RDP
 */

#pragma once

#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <stdlib.h>
#include <stdio.h>
#include <initguid.h>
#include <devpropdef.h>
#include <devpkey.h>
#include <cfgmgr32.h>
#include <swdevice.h>
#include <winioctl.h>
#include <dbt.h>
#include <rdp/rdpwd.h>
#include <rdpprotocol.h>
#include <terminpt.h>
#include <wine/debug.h>

#ifndef FILE_DEVICE_TERMSRV
#define FILE_DEVICE_TERMSRV 0x00000038
#endif

/* termsrv gives up on a connection that is not ready in this time */
#define RDP_TIBUS_READY_TIMEOUT     40000
#define RDP_INPUT_READY_TIMEOUT     20000
#define RDP_DEFAULT_PORT            3389

/* Returned when input is asked for before the input manager exists */
#define RDP_E_NO_INPUT_MANAGER      HRESULT_FROM_WIN32(ERROR_INVALID_STATE)

/* NT buffer too small in HRESULT form, as RequestLicensingCapabilities reports it */
#define RDP_E_BUFFER_TOO_SMALL      ((HRESULT)0xD0000023L)

/* Logon right of the listener security descriptor */
#define RDP_ACCESS_LOGON            0x00000020

#ifndef KEY_TERMSRV_SET_LED
#define KEY_TERMSRV_SET_LED         0x0008
#endif

#ifndef FILE_FLAG_SESSION_AWARE
#define FILE_FLAG_SESSION_AWARE     0x00800000
#endif

class CUMRDPProtocolManager;
class CUMRDPConnection;
struct RDP_DISPLAY_LINK;

extern LONG RdpCoreObjectCount;

/** @brief TS_INPT bus: one per process, parent of every session's devices. */
class CTiBus
{
public:
    CTiBus();
    ~CTiBus();

    HRESULT Initialize(_In_ ULONG Timeout);
    PCWSTR InstanceId() const { return m_InstanceId; }
    BOOL IsReady() const { return m_Ready; }

private:
    static VOID WINAPI CreateCallback(
        _In_ HSWDEVICE Device,
        _In_ HRESULT Result,
        _In_opt_ PVOID Context,
        _In_opt_ PCWSTR InstanceId);

    HSWDEVICE m_Device;
    HANDLE m_Created;
    HRESULT m_CreateResult;
    BOOL m_Ready;
    PWSTR m_InterfacePath;
    WCHAR m_InstanceId[MAX_DEVICE_ID_LEN];
};

/** @brief One TS_KBD or TS_MOU child and its control handles. */
class CTiDevice
{
public:
    CTiDevice(_In_ BOOL Keyboard);
    ~CTiDevice();

    HRESULT Create(_In_ CTiBus *Bus, _In_ ULONG SessionId);
    HRESULT Inject(_In_reads_bytes_(Size) const VOID *Data, _In_ ULONG Size);
    HRESULT WaitForWin32kHandle(_In_ ULONG Timeout, _Out_ PHANDLE Handle);
    HANDLE OverlappedHandle() const { return m_Overlapped; }
    BOOL IsOpen() const { return m_Control != INVALID_HANDLE_VALUE; }

private:
    static VOID WINAPI CreateCallback(
        _In_ HSWDEVICE Device,
        _In_ HRESULT Result,
        _In_opt_ PVOID Context,
        _In_opt_ PCWSTR InstanceId);

    HRESULT TryOpen();
    HRESULT GetWin32kHandle(_Out_ PHANDLE Handle);

public:
    /* Device interface arrivals are matched to devices by MUID */
    CTiDevice *m_NextWatch;
    GUID m_Muid;
    HANDLE m_Arrived;

private:
    BOOL m_Keyboard;
    ULONG m_SessionId;
    HSWDEVICE m_Device;
    HANDLE m_Created;
    HRESULT m_CreateResult;
    HANDLE m_Control;
    HANDLE m_Overlapped;
    WCHAR m_InstanceId[MAX_DEVICE_ID_LEN];
};

/** @brief Keyboard and mouse of one connection. */
class CTiSessionInput
{
public:
    CTiSessionInput();
    ~CTiSessionInput();

    HRESULT Create(_In_ CTiBus *Bus, _In_ ULONG SessionId, _In_ IRdpWdStack *Stack);
    HRESULT GetHandles(_Out_ HANDLE_PTR *Keyboard, _Out_ HANDLE_PTR *Mouse);
    VOID Keyboard(_In_reads_(Count) const KEYBOARD_INPUT_DATA *Data, _In_ ULONG Count);
    VOID Mouse(_In_reads_(Count) const MOUSE_INPUT_DATA *Data, _In_ ULONG Count);
    VOID Close();

private:
    static DWORD WINAPI IndicatorThread(_In_ LPVOID Context);
    VOID WatchIndicators();

    CRITICAL_SECTION m_Lock;
    CTiDevice m_KeyboardDevice;
    CTiDevice m_MouseDevice;
    IRdpWdStack *m_Stack;
    BOOL m_Ready;
    BOOL m_HaveSync;
    KEYBOARD_INPUT_DATA m_Sync;
    HANDLE m_Stop;
    HANDLE m_Thread;
};

/** @brief CLSID_UMRDPProtocolManager. */
class CUMRDPProtocolManager : public IWRdsProtocolManager
{
public:
    CUMRDPProtocolManager();
    ~CUMRDPProtocolManager();

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _Outptr_ void **Object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP Initialize(_In_ IWRdsProtocolSettings *Settings, _In_ PWRDS_SETTINGS WRdsSettings) override;
    STDMETHODIMP CreateListener(_In_ WCHAR *ListenerName, _Out_ IWRdsProtocolListener **Listener) override;
    STDMETHODIMP NotifyServiceStateChange(_In_ WRDS_SERVICE_STATE *State) override;
    STDMETHODIMP NotifySessionOfServiceStart(_In_ WRDS_SESSION_ID *SessionId) override;
    STDMETHODIMP NotifySessionOfServiceStop(_In_ WRDS_SESSION_ID *SessionId) override;
    STDMETHODIMP NotifySessionStateChange(_In_ WRDS_SESSION_ID *SessionId, _In_ ULONG EventId) override;
    STDMETHODIMP NotifySettingsChange(_In_ PWRDS_SETTINGS WRdsSettings) override;
    STDMETHODIMP Uninitialize() override;

    CTiBus *Bus();

private:
    LONG m_Refs;
    CRITICAL_SECTION m_Lock;
    CTiBus *m_Bus;
    IWRdsProtocolSettings *m_Settings;
    WRDS_SETTINGS m_MachinePolicy;
};

/** @brief TCP listener of one WinStation (RDP-Tcp). */
class CUMRDPListener : public IWRdsProtocolListener,
                       public IRdpListenerCallback
{
public:
    CUMRDPListener(_In_ CUMRDPProtocolManager *Manager);
    ~CUMRDPListener();

    HRESULT Initialize(_In_z_ PCWSTR Name);

    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _Outptr_ void **Object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP GetSettings(_In_ WRDS_LISTENER_SETTING_LEVEL Level, _Out_ PWRDS_LISTENER_SETTINGS Settings) override;
    STDMETHODIMP StartListen(_In_ IWRdsProtocolListenerCallback *Callback) override;
    STDMETHODIMP StopListen() override;

    VOID STDMETHODCALLTYPE OnConnected(_In_ IRdpTransport *Transport) override;

private:
    LONG m_Refs;
    CRITICAL_SECTION m_Lock;
    CUMRDPProtocolManager *m_Manager;
    IWRdsProtocolListenerCallback *m_Callback;
    IRdpListener *m_Listener;
    USHORT m_Port;
    WCHAR m_Name[64];
};

/** @brief CLSID_UMRDPConnection: one client connection. */
class CUMRDPConnection : public IWRdsProtocolConnection,
                         public IWRdsProtocolLicenseConnection,
                         public IWRdsProtocolShadowConnection,
                         public IWRdsProtocolLogonErrorRedirector,
                         public IWRdsConnectionRdp,
                         public IWRdsWddmIddProps,
                         public IWRdsWddmIddProps1,
                         public IRdpWdCallback
{
public:
    CUMRDPConnection(_In_ CUMRDPProtocolManager *Manager, _In_ IRdpTransport *Transport);
    ~CUMRDPConnection();

    HRESULT Initialize();
    VOID SetCallback(_In_ IWRdsProtocolConnectionCallback *Callback);

    /* IUnknown */
    STDMETHODIMP QueryInterface(_In_ REFIID Riid, _Outptr_ void **Object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* IWRdsProtocolConnection */
    STDMETHODIMP GetLogonErrorRedirector(_Out_ IWRdsProtocolLogonErrorRedirector **Redirector) override;
    STDMETHODIMP AcceptConnection() override;
    STDMETHODIMP GetClientData(_Out_ WRDS_CLIENT_DATA *ClientData) override;
    STDMETHODIMP GetClientMonitorData(_Out_ UINT *NumMonitors, _Out_ UINT *PrimaryMonitor) override;
    STDMETHODIMP GetUserCredentials(_Out_ WRDS_USER_CREDENTIAL *Credentials) override;
    STDMETHODIMP GetLicenseConnection(_Out_ IWRdsProtocolLicenseConnection **LicenseConnection) override;
    STDMETHODIMP AuthenticateClientToSession(_Out_ WRDS_SESSION_ID *SessionId) override;
    STDMETHODIMP NotifySessionId(_In_ WRDS_SESSION_ID *SessionId, _In_ HANDLE_PTR SessionHandle) override;
    STDMETHODIMP GetInputHandles(_Out_ HANDLE_PTR *Keyboard, _Out_ HANDLE_PTR *Mouse, _Out_ HANDLE_PTR *Beep) override;
    STDMETHODIMP GetVideoHandle(_Out_ HANDLE_PTR *Video) override;
    STDMETHODIMP ConnectNotify(_In_ ULONG SessionId) override;
    STDMETHODIMP IsUserAllowedToLogon(_In_ ULONG SessionId, _In_ HANDLE_PTR UserToken, _In_ WCHAR *DomainName, _In_ WCHAR *UserName) override;
    STDMETHODIMP SessionArbitrationEnumeration(_In_ HANDLE_PTR UserToken, _In_ BOOL SingleSessionPerUser, _Out_ ULONG *SessionIds, _Inout_ ULONG *Count) override;
    STDMETHODIMP LogonNotify(_In_ HANDLE_PTR ClientToken, _In_ WCHAR *UserName, _In_ WCHAR *DomainName, _In_ WRDS_SESSION_ID *SessionId, _Inout_ PWRDS_CONNECTION_SETTINGS Settings) override;
    STDMETHODIMP PreDisconnect(_In_ ULONG DisconnectReason) override;
    STDMETHODIMP DisconnectNotify() override;
    STDMETHODIMP Close() override;
    STDMETHODIMP GetProtocolStatus(_Out_ WRDS_PROTOCOL_STATUS *Status) override;
    STDMETHODIMP GetLastInputTime(_Out_ ULONG64 *LastInputTime) override;
    STDMETHODIMP SetErrorInfo(_In_ ULONG Error) override;
    STDMETHODIMP CreateVirtualChannel(_In_ CHAR *EndpointName, _In_ BOOL Static, _In_ ULONG Priority, _Out_ ULONG_PTR *Channel) override;
    STDMETHODIMP QueryProperty(_In_ GUID QueryType, _In_ ULONG EntriesIn, _In_ ULONG EntriesOut, _In_ PWRDS_PROPERTY_VALUE In, _Out_ PWRDS_PROPERTY_VALUE Out) override;
    STDMETHODIMP GetShadowConnection(_Out_ IWRdsProtocolShadowConnection **ShadowConnection) override;
    STDMETHODIMP NotifyCommandProcessCreated(_In_ ULONG SessionId) override;

    /* IWRdsProtocolLicenseConnection */
    STDMETHODIMP RequestLicensingCapabilities(_Out_ PWRDS_LICENSE_CAPABILITIES Caps, _Inout_ ULONG *Size) override;
    STDMETHODIMP SendClientLicense(_In_ BYTE *License, _In_ ULONG Size) override;
    STDMETHODIMP RequestClientLicense(_In_ BYTE *Reserve1, _In_ ULONG Reserve2, _Out_ BYTE *License, _Inout_ ULONG *Size) override;
    STDMETHODIMP ProtocolComplete(_In_ ULONG Complete) override;

    /* IWRdsProtocolShadowConnection */
    STDMETHODIMP Start(_In_ WCHAR *TargetServerName, _In_ DWORD TargetSessionId, _In_ BYTE HotKeyVk, _In_ USHORT HotkeyModifiers, _In_ IWRdsProtocolShadowCallback *ShadowCallback) override;
    STDMETHODIMP Stop() override;
    STDMETHODIMP DoTarget(_In_ BYTE *Param1, _In_ DWORD Param1Size, _In_ BYTE *Param2, _In_ DWORD Param2Size, _In_ BYTE *Param3, _In_ DWORD Param3Size, _In_ BYTE *Param4, _In_ DWORD Param4Size, _In_ WCHAR *ClientName) override;

    /* IWRdsProtocolLogonErrorRedirector */
    STDMETHODIMP OnBeginPainting() override;
    STDMETHODIMP RedirectStatus(_In_ LPCWSTR Message, _Out_ WRDS_LOGON_ERROR_REDIRECTOR_RESPONSE *Response) override;
    STDMETHODIMP RedirectMessage(_In_ LPCWSTR Caption, _In_ LPCWSTR Message, _In_ UINT Type, _Out_ WRDS_LOGON_ERROR_REDIRECTOR_RESPONSE *Response) override;
    STDMETHODIMP RedirectLogonError(_In_ LONG Status, _In_ LONG SubStatus, _In_ LPCWSTR Caption, _In_ LPCWSTR Message, _In_ UINT Type, _Out_ WRDS_LOGON_ERROR_REDIRECTOR_RESPONSE *Response) override;

    /* IWRdsConnectionRdp */
    STDMETHODIMP PrepareForAccept(_In_ BYTE *SslInfo, _In_ ULONG SslInfoSize, _In_ BYTE *Key, _In_ ULONG KeySize, _In_opt_ BYTE *SecurityDescriptor, _In_ ULONG SecurityDescriptorSize) override;
    STDMETHODIMP GetSecurityFilterCreds(_Out_ BYTE **Creds, _Out_ ULONG *CredsSize, _Out_ ULONG *CredsType) override;
    STDMETHODIMP GetSecurityFilterClientCerts(_Out_ BYTE **Certs, _Out_ ULONG *CertsSize) override;
    STDMETHODIMP GetSecurityFilterClientToken(_Out_ HANDLE_PTR *Token) override;
    STDMETHODIMP GetSecurityFilterIdentificationClientToken(_Out_ HANDLE_PTR *Token) override;
    STDMETHODIMP QueryLoadBalancingInfo(_Out_opt_ BYTE *Info, _Inout_ ULONG *InfoSize) override;
    STDMETHODIMP RedirectClient(_In_ BYTE *Info, _In_ ULONG InfoSize) override;
    STDMETHODIMP SendLogonErrorInfoToClient(_In_ ULONG ErrorNotificationType, _In_ ULONG ErrorNotificationData) override;
    STDMETHODIMP PreCreate() override;
    STDMETHODIMP SendPolicyData(_In_ WTS_POLICY_DATA *PolicyData) override;
    STDMETHODIMP SetConnectionProperty(_In_ REFGUID PropertyId, _In_ PWTS_PROPERTY_VALUE Value) override;

    /* IWRdsWddmIddProps and IWRdsWddmIddProps1 */
    STDMETHODIMP GetHardwareId(_Out_writes_(Count) WCHAR *HardwareId, _In_ DWORD Count) override;
    STDMETHODIMP OnDriverLoad(_In_ ULONG SessionId, _In_ HANDLE_PTR DriverHandle) override;
    STDMETHODIMP OnDriverLoad(_In_ ULONG SessionId, _In_ LPCWSTR DeviceInstance) override;
    STDMETHODIMP OnDriverUnload(_In_ ULONG SessionId) override;
    STDMETHODIMP EnableWddmIdd(_In_ BOOL Enabled) override;

    /* IRdpWdCallback */
    VOID STDMETHODCALLTYPE OnStartLicensing() override;
    VOID STDMETHODCALLTYPE OnShareActive() override;
    VOID STDMETHODCALLTYPE OnKeyboardInput(_In_reads_(Count) const KEYBOARD_INPUT_DATA *Data, _In_ ULONG Count) override;
    VOID STDMETHODCALLTYPE OnMouseInput(_In_reads_(Count) const MOUSE_INPUT_DATA *Data, _In_ ULONG Count) override;
    HRESULT STDMETHODCALLTYPE AuthorizeClient(_In_ HANDLE IdentificationToken) override;
    VOID STDMETHODCALLTYPE OnDisconnected(_In_ ULONG Reason, _In_ HRESULT Status) override;

private:
    HRESULT StartStack();
    IWRdsProtocolConnectionCallback *GetCallback();

    LONG m_Refs;
    CRITICAL_SECTION m_Lock;
    CUMRDPProtocolManager *m_Manager;
    IRdpTransport *m_Transport;
    IRdpWdStack *m_Stack;
    IWRdsProtocolConnectionCallback *m_Callback;
    CTiSessionInput *m_Input;

    BOOL m_HaveSslInfo;
    RDP_SSL_INFO m_SslInfo;
    BYTE m_Key[RDP_CONNECTION_KEY_SIZE];
    PBYTE m_SecurityDescriptor;
    ULONG m_SecurityDescriptorSize;
    BOOL m_HavePolicy;
    WTS_POLICY_DATA m_Policy;

    BOOL m_Started;
    BOOL m_Closed;
    BOOL m_Broken;
    ULONG m_SessionId;
    ULONG m_ConnectionId;
    ULONG m_ErrorInfo;

    /* The session display is an indirect display, graphics start when its driver loads */
    BOOL m_WddmIdd;
    ULONG m_DisplayGeneration;
    RDP_DISPLAY_LINK *m_IddDevice;
};

PVOID RdpCoreAlloc(_In_ SIZE_T Size);
VOID RdpCoreFree(_In_opt_ PVOID Block);
