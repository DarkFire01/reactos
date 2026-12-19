/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     rdpbase.dll internal interface: TCP transport and security filter
 */

#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>

/* X.224 negotiation protocol bits (MS-RDPBCGR 2.2.1.1.1) */
#define RDP_PROTOCOL_RDP        0x00000000
#define RDP_PROTOCOL_SSL        0x00000001
#define RDP_PROTOCOL_HYBRID     0x00000002
#define RDP_PROTOCOL_RDSTLS     0x00000004
#define RDP_PROTOCOL_HYBRID_EX  0x00000008
#define RDP_PROTOCOL_RDSAAD     0x00000010

/* Early User Authorization Result PDU values */
#define RDP_AUTHZ_SUCCESS       0x00000000
#define RDP_AUTHZ_ACCESS_DENIED 0x00000005

typedef struct _RDP_SECFILTER_SETTINGS
{
    ULONG Protocol;                 /* RDP_PROTOCOL_SSL, HYBRID or HYBRID_EX */
    PCCERT_CONTEXT Certificate;     /* used when set, else looked up by hash */
    BYTE CertificateHash[20];
    ULONG CertificateHashSize;
    WCHAR StoreName[128];           /* LOCAL_MACHINE system store */
    BOOL MutualAuth;                /* ask the client for a certificate */
} RDP_SECFILTER_SETTINGS, *PRDP_SECFILTER_SETTINGS;

/**
 * @brief Byte stream to one client. Reads and writes go through the security
 *        filter once ActivateSecurity succeeded.
 */
struct IRdpTransport
{
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;

    /** @brief Reads exactly Size bytes. */
    virtual HRESULT STDMETHODCALLTYPE ReadExact(_Out_writes_bytes_(Size) PVOID Buffer, _In_ ULONG Size) = 0;
    /** @brief Writes the whole buffer, split into records as needed. Thread safe. */
    virtual HRESULT STDMETHODCALLTYPE Write(_In_reads_bytes_(Size) const VOID *Buffer, _In_ ULONG Size) = 0;
    /** @brief Acquires credentials for the selected protocol; done before the X.224 confirm. */
    virtual HRESULT STDMETHODCALLTYPE PrepareSecurity(_In_ const RDP_SECFILTER_SETTINGS *Settings) = 0;
    /** @brief Runs the TLS or CredSSP handshake prepared by PrepareSecurity. */
    virtual HRESULT STDMETHODCALLTYPE ActivateSecurity() = 0;
    /** @brief Sends the HYBRID_EX Early User Authorization Result. */
    virtual HRESULT STDMETHODCALLTYPE SendAuthorizationResult(_In_ ULONG Result) = 0;
    virtual ULONG STDMETHODCALLTYPE GetSecurityProtocol() = 0;
    /** @brief Duplicated primary token of the NLA user. */
    virtual HRESULT STDMETHODCALLTYPE GetUserToken(_Out_ PHANDLE Token) = 0;
    /** @brief Duplicated identification token of the NLA user. */
    virtual HRESULT STDMETHODCALLTYPE GetIdentificationToken(_Out_ PHANDLE Token) = 0;
    /** @brief Serialized NLA credentials, LocalFree the result. */
    virtual HRESULT STDMETHODCALLTYPE GetUserCredentials(_Outptr_result_bytebuffer_(*Size) PBYTE *Creds, _Out_ PULONG Size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPeerAddress(_Out_ SOCKADDR_STORAGE *Address) = 0;
    /** @brief Closes the socket; pending reads fail. */
    virtual VOID STDMETHODCALLTYPE Close() = 0;
};

struct IRdpListenerCallback
{
    /** @brief A new TCP connection. The callee takes its own reference on Transport. */
    virtual VOID STDMETHODCALLTYPE OnConnected(_In_ IRdpTransport *Transport) = 0;
};

struct IRdpListener
{
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;
    virtual HRESULT STDMETHODCALLTYPE Start(_In_ IRdpListenerCallback *Callback) = 0;
    virtual VOID STDMETHODCALLTYPE Stop() = 0;
};

EXTERN_C
HRESULT
WINAPI
RdpBaseCreateTcpListener(
    _In_ USHORT Port,
    _Outptr_ IRdpListener **Listener);

/** @brief Wraps a connected socket; used by tests and the listener. */
EXTERN_C
HRESULT
WINAPI
RdpBaseCreateSocketTransport(
    _In_ SOCKET Socket,
    _Outptr_ IRdpTransport **Transport);
