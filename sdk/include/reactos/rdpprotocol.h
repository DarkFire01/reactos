/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Private interfaces between TermService and the RDP protocol provider
 */

#pragma once

#include <wtsprotocol.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief COM class of the RDP protocol manager (LoadableProtocol_Object of RDP-Tcp). */
EXTERN_C const CLSID DECLSPEC_SELECTANY CLSID_UMRDPProtocolManager =
    {0x5828227c, 0x20cf, 0x4408, {0xb7, 0x3f, 0x73, 0xab, 0x70, 0xb8, 0x84, 0x9f}};

/** @brief COM class of one RDP connection object. */
EXTERN_C const CLSID DECLSPEC_SELECTANY CLSID_UMRDPConnection =
    {0xfb332ae7, 0x00a0, 0x4208, {0x92, 0xb7, 0x20, 0x41, 0x0c, 0xa8, 0x38, 0x2b}};

EXTERN_C const IID DECLSPEC_SELECTANY IID_IWRdsConnectionRdp =
    {0x753e526f, 0x8470, 0x45b0, {0xbc, 0x2e, 0x8f, 0x7f, 0xc0, 0x57, 0xa3, 0x51}};

/* Optional interfaces TermService probes for; this provider does not expose them */
EXTERN_C const IID DECLSPEC_SELECTANY IID_IWTSConnectionPrivate =
    {0xe32b099d, 0xe76e, 0x4fc5, {0x86, 0x1d, 0xee, 0x9b, 0xc1, 0x71, 0x5e, 0x19}};
EXTERN_C const IID DECLSPEC_SELECTANY IID_IWRdsProtocolDebugListener =
    {0x6d07cf89, 0xc0e3, 0x451d, {0x8f, 0x8a, 0x11, 0x66, 0xee, 0x17, 0xe3, 0x3d}};
EXTERN_C const IID DECLSPEC_SELECTANY IID_IWTSRedirectedAuthenticationKeyList =
    {0x4960f2fe, 0xde33, 0x4ae2, {0x93, 0x96, 0xf7, 0x1e, 0xfc, 0x4f, 0x93, 0x79}};

/* SecurityLayer values of RDP_SSL_INFO and the WinStation key */
#define RDP_SECURITY_LAYER_RDP        0
#define RDP_SECURITY_LAYER_NEGOTIATE  1
#define RDP_SECURITY_LAYER_SSL        2

/**
 * @brief TLS settings block passed to IWRdsConnectionRdp::PrepareForAccept.
 *
 * Layout matches what 26100 termsrv hands the protocol (288 bytes).
 */
typedef struct _RDP_SSL_INFO
{
    BYTE SecurityLayer;             /* RDP_SECURITY_LAYER_*, WinStation SecurityLayer */
    BYTE UserAuthentication;        /* nonzero requires NLA, WinStation UserAuthentication */
    BYTE CertificateHash[20];       /* SHA1 thumbprint of the server certificate */
    BYTE Reserved1[2];
    ULONG CertificateSource;        /* RDP_CERT_SOURCE_* */
    WCHAR StoreName[128];           /* LOCAL_MACHINE system store holding the certificate */
    BYTE AllowNegotiation;          /* WinStation fAllowSecProtocolNegotiation, default 1 */
    BYTE Reserved2[3];
} RDP_SSL_INFO, *PRDP_SSL_INFO;

C_ASSERT(sizeof(RDP_SSL_INFO) == 288);
C_ASSERT(FIELD_OFFSET(RDP_SSL_INFO, CertificateSource) == 24);
C_ASSERT(FIELD_OFFSET(RDP_SSL_INFO, StoreName) == 28);
C_ASSERT(FIELD_OFFSET(RDP_SSL_INFO, AllowNegotiation) == 284);

/* Where CertificateHash came from */
#define RDP_CERT_SOURCE_NONE        0
#define RDP_CERT_SOURCE_SELF_SIGNED 1   /* WinStations SelfSignedCertificate, store SelfSignedCertStore */
#define RDP_CERT_SOURCE_TEMPLATE    2   /* WinStations TemplateCertificate */
#define RDP_CERT_SOURCE_LISTENER    3   /* <listener> SSLCertificateSHA1Hash, store "My" */

/** @brief Size of the connection key blob of PrepareForAccept. */
#define RDP_CONNECTION_KEY_SIZE 12

#undef INTERFACE
#define INTERFACE IWRdsConnectionRdp

/**
 * @brief RDP specific connection interface TermService queries on IWRdsProtocolConnection.
 *
 * All methods are optional for TermService; vtable order matches 26100.
 */
DECLARE_INTERFACE_(IWRdsConnectionRdp, IUnknown)
{
    STDMETHOD(QueryInterface)(THIS_ _In_ REFIID riid, _Outptr_ void **ppv) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;

    /**
     * @brief Called once before the connection sequence runs. SslInfo is RDP_SSL_INFO
     * (288 bytes), Key is 12 bytes, SecurityDescriptor is the listener's self relative SD.
     */
    STDMETHOD(PrepareForAccept)(THIS_
        _In_reads_bytes_(SslInfoSize) BYTE *SslInfo,
        _In_ ULONG SslInfoSize,
        _In_reads_bytes_(KeySize) BYTE *Key,
        _In_ ULONG KeySize,
        _In_reads_bytes_opt_(SecurityDescriptorSize) BYTE *SecurityDescriptor,
        _In_ ULONG SecurityDescriptorSize) PURE;
    /** @brief NLA credentials (SecPkgContext_ClientCreds blob) in CoTaskMemAlloc memory. */
    STDMETHOD(GetSecurityFilterCreds)(THIS_
        _Outptr_result_bytebuffer_(*CredsSize) BYTE **Creds,
        _Out_ ULONG *CredsSize,
        _Out_ ULONG *CredsType) PURE;
    STDMETHOD(GetSecurityFilterClientCerts)(THIS_
        _Outptr_result_bytebuffer_(*CertsSize) BYTE **Certs,
        _Out_ ULONG *CertsSize) PURE;
    /** @brief Returns a duplicated primary token of the NLA user; caller closes it. */
    STDMETHOD(GetSecurityFilterClientToken)(THIS_ _Out_ HANDLE_PTR *Token) PURE;
    /** @brief Returns a duplicated identification token of the NLA user; caller closes it. */
    STDMETHOD(GetSecurityFilterIdentificationClientToken)(THIS_ _Out_ HANDLE_PTR *Token) PURE;
    STDMETHOD(QueryLoadBalancingInfo)(THIS_
        _Out_writes_bytes_opt_(*InfoSize) BYTE *Info,
        _Inout_ ULONG *InfoSize) PURE;
    STDMETHOD(RedirectClient)(THIS_
        _In_reads_bytes_(InfoSize) BYTE *Info,
        _In_ ULONG InfoSize) PURE;
    STDMETHOD(SendLogonErrorInfoToClient)(THIS_ _In_ ULONG ErrorNotificationType, _In_ ULONG ErrorNotificationData) PURE;
    STDMETHOD(PreCreate)(THIS) PURE;
    /** @brief Sent after PrepareForAccept; the connection sequence starts here. */
    STDMETHOD(SendPolicyData)(THIS_ _In_ WTS_POLICY_DATA *PolicyData) PURE;
    STDMETHOD(SetConnectionProperty)(THIS_ _In_ REFGUID PropertyId, _In_ PWTS_PROPERTY_VALUE Value) PURE;
};

#undef INTERFACE

/* GetSecurityFilterCreds CredsType values */
#define RDP_SECFILTER_CREDS_SSPI    1
#define RDP_SECFILTER_CREDS_RDSTLS  2

/* Client license PDU TermService sends in per user, no license server mode */
#define RDP_LICENSE_VALID_CLIENT_PDU \
    { 0xFF, 0x03, 0x10, 0x00, 0x07, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00 }

#ifdef __cplusplus
}
#endif
