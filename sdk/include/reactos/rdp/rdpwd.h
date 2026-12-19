/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     rdpserverbase.dll internal interface: user mode winstation driver stack
 */

#pragma once

#include <rdp/rdpbase.h>
#include <ntddkbd.h>
#include <ntddmou.h>
#include <wtsprotocol.h>

/* SecurityLevel of RDP_WD_CONFIG, the negotiation rules of the X.224 confirm */
#define RDP_WD_SECURITY_RDP        0   /* standard RDP security only */
#define RDP_WD_SECURITY_NEGOTIATE  1   /* best protocol the client offers */
#define RDP_WD_SECURITY_SSL        2   /* TLS or better */
#define RDP_WD_SECURITY_SSL_NLA    3   /* NLA required */

/* Disconnect reasons reported through OnDisconnected */
#define RDP_WD_DISCONNECT_NETWORK      1
#define RDP_WD_DISCONNECT_PROTOCOL     2
#define RDP_WD_DISCONNECT_CLIENT       3
#define RDP_WD_DISCONNECT_SERVER       4

typedef struct _RDP_MONITOR_DEF
{
    LONG Left;
    LONG Top;
    LONG Right;
    LONG Bottom;
    ULONG Flags;
} RDP_MONITOR_DEF;

#define RDP_MAX_MONITORS 16

typedef struct _RDP_WD_LAYOUT
{
    ULONG Count;
    RDP_MONITOR_DEF Monitors[RDP_MAX_MONITORS];
} RDP_WD_LAYOUT;

typedef struct _RDP_WD_UPDATE
{
    const BYTE *Pixels;
    ULONG Width;
    ULONG Height;
    ULONG Stride;
    ULONG Monitor;
    RECT Dirty;
    BOOL Move;
    POINT Source;
} RDP_WD_UPDATE;

typedef struct _RDP_WD_CONFIG
{
    ULONG SecurityLevel;                /* RDP_WD_SECURITY_* */
    RDP_SECFILTER_SETTINGS Security;    /* certificate for TLS and CredSSP */
    BOOL DomainJoined;                  /* adds the redirected authentication flag */
    BOOL MultiTransport;
    BOOL RelativeMouse;
    BOOL HorizontalWheel;
    ULONG MaxWidth;
    ULONG MaxHeight;
    ULONG EncryptionLevel;              /* MinEncryptionLevel of the policy, 0 to 4 */
} RDP_WD_CONFIG, *PRDP_WD_CONFIG;

/** @brief Events from the stack to the protocol manager (rdpcorets). */
struct IRdpWdCallback
{
    /** @brief Client Info arrived; licensing waits for LicensingComplete. */
    virtual VOID STDMETHODCALLTYPE OnStartLicensing() = 0;
    /** @brief The share is active (font map sent). */
    virtual VOID STDMETHODCALLTYPE OnShareActive() = 0;
    virtual VOID STDMETHODCALLTYPE OnKeyboardInput(_In_reads_(Count) const KEYBOARD_INPUT_DATA *Data, _In_ ULONG Count) = 0;
    virtual VOID STDMETHODCALLTYPE OnMouseInput(_In_reads_(Count) const MOUSE_INPUT_DATA *Data, _In_ ULONG Count) = 0;
    /** @brief Checks the NLA or RDSTLS user against the listener security descriptor. */
    virtual HRESULT STDMETHODCALLTYPE AuthorizeClient(_In_ HANDLE IdentificationToken) = 0;
    /** @brief Fires once when the connection ends; Status is the cause. */
    virtual VOID STDMETHODCALLTYPE OnDisconnected(_In_ ULONG Reason, _In_ HRESULT Status) = 0;
};

/** @brief One RDP connection from X.224 to the input loop. */
struct IRdpWdStack
{
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;

    /** @brief Starts the worker thread that runs the connection sequence. */
    virtual HRESULT STDMETHODCALLTYPE Start(_In_ const RDP_WD_CONFIG *Config) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetClientData(_Out_ WTS_CLIENT_DATA *ClientData) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetClientMonitorData(_Out_ PUINT NumMonitors, _Out_ PUINT PrimaryMonitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUserCredentials(_Out_ WTS_USER_CREDENTIAL *Credentials) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLicensingCapabilities(_Out_ WTS_LICENSE_CAPABILITIES *Caps) = 0;
    /** @brief Sends one licensing PDU (preamble and message) to the client. */
    virtual HRESULT STDMETHODCALLTYPE SendLicensePdu(_In_reads_bytes_(Size) const BYTE *Pdu, _In_ ULONG Size) = 0;
    /**
     * @brief Sends a licensing PDU and waits for the client answer.
     *        A reply larger than *ReplySize fails with the needed size in *ReplySize.
     */
    virtual HRESULT STDMETHODCALLTYPE RequestClientLicense(_In_reads_bytes_(Size) const BYTE *Pdu, _In_ ULONG Size, _Out_writes_bytes_to_opt_(*ReplySize, *ReplySize) PBYTE Reply, _Inout_ PULONG ReplySize) = 0;
    virtual HRESULT STDMETHODCALLTYPE LicensingComplete(_In_ ULONG Complete) = 0;
    /** @brief The session is connected; the stack may send Demand Active. */
    virtual HRESULT STDMETHODCALLTYPE ConnectShare(_In_ ULONG SessionId) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetKeyboardIndicators(_In_ USHORT LedFlags) = 0;
    /** @brief Save Session Info: logon notification to the client. */
    virtual HRESULT STDMETHODCALLTYPE NotifyLogon(_In_ ULONG SessionId, _In_opt_ PCWSTR UserName, _In_opt_ PCWSTR Domain) = 0;
    virtual HRESULT STDMETHODCALLTYPE SendLogonError(_In_ ULONG ErrorType, _In_ ULONG ErrorData) = 0;
    /** @brief Opens a channel endpoint for the session; returns a pipe handle. */
    virtual HRESULT STDMETHODCALLTYPE CreateVirtualChannel(_In_z_ PCSTR Name, _In_ BOOL Static, _In_ ULONG Priority, _Out_ PHANDLE Pipe) = 0;
    virtual ULONG64 STDMETHODCALLTYPE GetLastInputTime() = 0;
    /** @brief Sends Set Error Info, then the MCS disconnect, and closes. */
    virtual VOID STDMETHODCALLTYPE Disconnect(_In_ ULONG ErrorInfo) = 0;
    virtual VOID STDMETHODCALLTYPE GetDisplayLayout(_Out_ RDP_WD_LAYOUT *Layout) = 0;
    virtual HRESULT STDMETHODCALLTYPE PresentDisplay(_In_ const RDP_WD_UPDATE *Update) = 0;
};

EXTERN_C
HRESULT
WINAPI
RdpWdCreateStack(
    _In_ IRdpTransport *Transport,
    _In_ IRdpWdCallback *Callback,
    _Outptr_ IRdpWdStack **Stack);
