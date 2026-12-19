/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Server security filter: TLS through Schannel, NLA through CREDSSP
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(rdpbase);

/* fContextReq for the server side, MUTUAL_AUTH added for client certificates */
#define RDP_ASC_REQ (ASC_REQ_STREAM | ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | \
                     ASC_REQ_CONFIDENTIALITY | ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT)

/* Encrypting a two byte alert with this quality of protection sends a TLS alert */
#define RDP_SECQOP_ALERT 0x40000000

#ifndef STATUS_LOGON_FAILURE
#define STATUS_LOGON_FAILURE ((NTSTATUS)0xC000006DL)
#endif

CRdpSecFilter::CRdpSecFilter()
    : m_Protocol(0),
      m_Certificate(NULL),
      m_HaveCred(FALSE),
      m_HaveContext(FALSE),
      m_ContextReq(RDP_ASC_REQ)
{
    SecInvalidateHandle(&m_Cred);
    SecInvalidateHandle(&m_Context);
    ZeroMemory(&m_Sizes, sizeof(m_Sizes));
}

CRdpSecFilter::~CRdpSecFilter()
{
    if (m_HaveContext)
        DeleteSecurityContext(&m_Context);
    if (m_HaveCred)
        FreeCredentialsHandle(&m_Cred);
    if (m_Certificate)
        CertFreeCertificateContext(m_Certificate);
}

HRESULT
CRdpSecFilter::LoadCertificate(
    _In_ const RDP_SECFILTER_SETTINGS *Settings)
{
    HCERTSTORE Store;
    CRYPT_HASH_BLOB Hash;

    if (Settings->Certificate)
    {
        m_Certificate = CertDuplicateCertificateContext(Settings->Certificate);
        return S_OK;
    }

    if (Settings->CertificateHashSize == 0 || Settings->StoreName[0] == UNICODE_NULL)
        return SEC_E_NO_CREDENTIALS;

    Store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W,
                          0,
                          0,
                          CERT_SYSTEM_STORE_LOCAL_MACHINE | CERT_STORE_OPEN_EXISTING_FLAG |
                          CERT_STORE_READONLY_FLAG,
                          Settings->StoreName);
    if (!Store)
        return HRESULT_FROM_WIN32(GetLastError());

    Hash.cbData = Settings->CertificateHashSize;
    Hash.pbData = (PBYTE)Settings->CertificateHash;
    m_Certificate = CertFindCertificateInStore(Store,
                                               X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                               0,
                                               CERT_FIND_SHA1_HASH,
                                               &Hash,
                                               NULL);
    CertCloseStore(Store, 0);

    /* A missing certificate is reported as missing credentials */
    if (!m_Certificate)
        return SEC_E_NO_CREDENTIALS;

    return S_OK;
}

/* SCH_CREDENTIALS is taken from build 22550 on; older Schannel wants SCHANNEL_CRED */
static
BOOL
RdpUseSchCredentials()
{
    OSVERSIONINFOEXW Version;
    DWORDLONG Mask = 0;

    ZeroMemory(&Version, sizeof(Version));
    Version.dwOSVersionInfoSize = sizeof(Version);
    Version.dwMajorVersion = 10;
    Version.dwMinorVersion = 0;
    Version.dwBuildNumber = 22550;
    VER_SET_CONDITION(Mask, VER_MAJORVERSION, VER_GREATER_EQUAL);
    VER_SET_CONDITION(Mask, VER_MINORVERSION, VER_GREATER_EQUAL);
    VER_SET_CONDITION(Mask, VER_BUILDNUMBER, VER_GREATER_EQUAL);
    return VerifyVersionInfoW(&Version, VER_MAJORVERSION | VER_MINORVERSION | VER_BUILDNUMBER, Mask);
}

HRESULT
CRdpSecFilter::Initialize(
    _In_ const RDP_SECFILTER_SETTINGS *Settings)
{
    SCH_CREDENTIALS SchCred;
    SCHANNEL_CRED OldCred;
    CREDSSP_CRED CredSspCred;
    TimeStamp Expiry;
    PVOID AuthData;
    PCWSTR Package;
    BOOL Nla;
    SECURITY_STATUS Status;
    DWORD Flags;
    HRESULT hr;

    m_Protocol = Settings->Protocol;
    Nla = (m_Protocol == RDP_PROTOCOL_HYBRID || m_Protocol == RDP_PROTOCOL_HYBRID_EX);

    hr = LoadCertificate(Settings);
    if (FAILED(hr))
    {
        ERR("No server certificate, hr 0x%lx\n", hr);
        return hr;
    }

    /* TLS alone validates nothing on the client side; CredSSP decides itself */
    Flags = Nla ? 0 : (SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS);
    if (Settings->MutualAuth && m_Protocol == RDP_PROTOCOL_SSL)
        m_ContextReq |= ASC_REQ_MUTUAL_AUTH;

    if (RdpUseSchCredentials())
    {
        ZeroMemory(&SchCred, sizeof(SchCred));
        SchCred.dwVersion = SCH_CREDENTIALS_VERSION;
        SchCred.cCreds = 1;
        SchCred.paCred = &m_Certificate;
        SchCred.dwFlags = Flags;
        AuthData = &SchCred;
    }
    else
    {
        ZeroMemory(&OldCred, sizeof(OldCred));
        OldCred.dwVersion = SCHANNEL_CRED_VERSION;
        OldCred.cCreds = 1;
        OldCred.paCred = &m_Certificate;
        OldCred.grbitEnabledProtocols = SP_PROT_TLS1_0_SERVER | SP_PROT_TLS1_1_SERVER | SP_PROT_TLS1_2_SERVER;
        OldCred.dwFlags = Flags;
        AuthData = &OldCred;
    }

    if (Nla)
    {
        ZeroMemory(&CredSspCred, sizeof(CredSspCred));
        CredSspCred.Type = (CREDSPP_SUBMIT_TYPE)0;
        CredSspCred.pSchannelCred = AuthData;
        CredSspCred.pSpnegoCred = NULL;
        AuthData = &CredSspCred;
        Package = CREDSSP_NAME;
    }
    else
    {
        Package = SCHANNEL_NAME_W;
    }

    Status = AcquireCredentialsHandleW(NULL,
                                       (LPWSTR)Package,
                                       SECPKG_CRED_INBOUND,
                                       NULL,
                                       AuthData,
                                       NULL,
                                       NULL,
                                       &m_Cred,
                                       &Expiry);
    if (Status != SEC_E_OK)
    {
        WARN("AcquireCredentialsHandle(%S) failed 0x%lx\n", Package, Status);
        return Status;
    }

    m_HaveCred = TRUE;
    return S_OK;
}

HRESULT
CRdpSecFilter::Accept(
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ ULONG InputSize,
    _Out_ PULONG Consumed,
    _Outptr_result_bytebuffer_maybenull_(*OutputSize) PBYTE *Output,
    _Out_ PULONG OutputSize,
    _Out_ PBOOL Complete)
{
    SecBuffer InBuffers[2];
    SecBuffer OutBuffer;
    SecBufferDesc InDesc;
    SecBufferDesc OutDesc;
    SECURITY_STATUS Status;
    TimeStamp Expiry;
    ULONG Attributes = 0;

    *Consumed = 0;
    *Output = NULL;
    *OutputSize = 0;
    *Complete = FALSE;

    InBuffers[0].BufferType = SECBUFFER_TOKEN;
    InBuffers[0].cbBuffer = InputSize;
    InBuffers[0].pvBuffer = Input;
    InBuffers[1].BufferType = SECBUFFER_EMPTY;
    InBuffers[1].cbBuffer = 0;
    InBuffers[1].pvBuffer = NULL;
    InDesc.ulVersion = SECBUFFER_VERSION;
    InDesc.cBuffers = 2;
    InDesc.pBuffers = InBuffers;

    OutBuffer.BufferType = SECBUFFER_TOKEN;
    OutBuffer.cbBuffer = 0;
    OutBuffer.pvBuffer = NULL;
    OutDesc.ulVersion = SECBUFFER_VERSION;
    OutDesc.cBuffers = 1;
    OutDesc.pBuffers = &OutBuffer;

    Status = AcceptSecurityContext(&m_Cred,
                                   m_HaveContext ? &m_Context : NULL,
                                   InputSize ? &InDesc : NULL,
                                   m_ContextReq,
                                   SECURITY_NATIVE_DREP,
                                   &m_Context,
                                   &OutDesc,
                                   &Attributes,
                                   &Expiry);
    if (Status != SEC_E_INCOMPLETE_MESSAGE && !m_HaveContext && SecIsValidHandle(&m_Context))
        m_HaveContext = TRUE;

    if (OutBuffer.pvBuffer && OutBuffer.cbBuffer)
    {
        *Output = (PBYTE)OutBuffer.pvBuffer;
        *OutputSize = OutBuffer.cbBuffer;
    }
    else if (OutBuffer.pvBuffer)
    {
        FreeContextBuffer(OutBuffer.pvBuffer);
    }

    if (Status == SEC_E_INCOMPLETE_MESSAGE)
        return SEC_I_CONTINUE_NEEDED;

    *Consumed = InputSize;
    if (InBuffers[1].BufferType == SECBUFFER_EXTRA && InBuffers[1].cbBuffer <= InputSize)
        *Consumed = InputSize - InBuffers[1].cbBuffer;

    if (Status == SEC_E_OK)
    {
        Status = QueryContextAttributesW(&m_Context, SECPKG_ATTR_STREAM_SIZES, &m_Sizes);
        if (Status != SEC_E_OK)
            return Status;
        *Complete = TRUE;
        return S_OK;
    }

    /* Positive codes keep the handshake going, COMPLETE_NEEDED is not special */
    if (Status > 0)
        return SEC_I_CONTINUE_NEEDED;

    return Status;
}

VOID
CRdpSecFilter::FreeOutput(
    _In_opt_ PBYTE Output)
{
    if (Output)
        FreeContextBuffer(Output);
}

static
UCHAR
RdpStatusToAlert(
    _In_ HRESULT Error)
{
    switch (Error)
    {
        case SEC_E_UNTRUSTED_ROOT:
            return 48;
        case SEC_E_ILLEGAL_MESSAGE:
            return 10;
        case SEC_E_CERT_UNKNOWN:
            return 42;
        case SEC_E_CERT_EXPIRED:
            return 45;
        case SEC_E_DECRYPT_FAILURE:
            return 21;
        case (HRESULT)STATUS_LOGON_FAILURE:
        case SEC_E_LOGON_DENIED:
            return 49;
        default:
            return 80;
    }
}

HRESULT
CRdpSecFilter::BuildAlert(
    _In_ HRESULT Error,
    _Outptr_result_bytebuffer_maybenull_(*OutputSize) PBYTE *Output,
    _Out_ PULONG OutputSize)
{
    SCHANNEL_ALERT_TOKEN Alert;
    SecBuffer Buffer;
    SecBufferDesc Desc;
    SecBuffer OutBuffer;
    SecBufferDesc OutDesc;
    ULONG Attributes;
    SECURITY_STATUS Status;

    *Output = NULL;
    *OutputSize = 0;
    if (!m_HaveContext)
        return E_FAIL;

    Alert.dwTokenType = SCHANNEL_ALERT;
    Alert.dwAlertType = TLS1_ALERT_FATAL;
    Alert.dwAlertNumber = RdpStatusToAlert(Error);
    Buffer.BufferType = SECBUFFER_TOKEN;
    Buffer.cbBuffer = sizeof(Alert);
    Buffer.pvBuffer = &Alert;
    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = 1;
    Desc.pBuffers = &Buffer;

    Status = ApplyControlToken(&m_Context, &Desc);
    if (Status != SEC_E_OK)
        return Status;

    OutBuffer.BufferType = SECBUFFER_TOKEN;
    OutBuffer.cbBuffer = 0;
    OutBuffer.pvBuffer = NULL;
    OutDesc.ulVersion = SECBUFFER_VERSION;
    OutDesc.cBuffers = 1;
    OutDesc.pBuffers = &OutBuffer;
    Status = AcceptSecurityContext(&m_Cred, &m_Context, NULL, m_ContextReq, SECURITY_NATIVE_DREP, NULL, &OutDesc, &Attributes, NULL);
    if (OutBuffer.pvBuffer && OutBuffer.cbBuffer)
    {
        *Output = (PBYTE)OutBuffer.pvBuffer;
        *OutputSize = OutBuffer.cbBuffer;
        return S_OK;
    }
    if (OutBuffer.pvBuffer)
        FreeContextBuffer(OutBuffer.pvBuffer);
    return FAILED(Status) ? Status : E_FAIL;
}

HRESULT
CRdpSecFilter::Encrypt(
    _Inout_updates_bytes_(Size + m_Sizes.cbHeader + m_Sizes.cbTrailer) PBYTE Record,
    _In_ ULONG Size,
    _Out_ PULONG RecordSize)
{
    SecBuffer Buffers[4];
    SecBufferDesc Desc;
    SECURITY_STATUS Status;

    *RecordSize = 0;
    if (Size == 0 || Size > m_Sizes.cbMaximumMessage)
        return E_INVALIDARG;

    Buffers[0].BufferType = SECBUFFER_STREAM_HEADER;
    Buffers[0].cbBuffer = m_Sizes.cbHeader;
    Buffers[0].pvBuffer = Record;
    Buffers[1].BufferType = SECBUFFER_DATA;
    Buffers[1].cbBuffer = Size;
    Buffers[1].pvBuffer = Record + m_Sizes.cbHeader;
    Buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;
    Buffers[2].cbBuffer = m_Sizes.cbTrailer;
    Buffers[2].pvBuffer = Record + m_Sizes.cbHeader + Size;
    Buffers[3].BufferType = SECBUFFER_EMPTY;
    Buffers[3].cbBuffer = 0;
    Buffers[3].pvBuffer = NULL;
    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = 4;
    Desc.pBuffers = Buffers;

    Status = EncryptMessage(&m_Context, 0, &Desc, 0);
    if (Status != SEC_E_OK)
        return Status;

    /* The trailer may come back shorter than reserved; keep the record contiguous */
    *RecordSize = Buffers[0].cbBuffer + Buffers[1].cbBuffer + Buffers[2].cbBuffer;
    return S_OK;
}

HRESULT
CRdpSecFilter::Decrypt(
    _Inout_updates_bytes_(Size) PBYTE Buffer,
    _In_ ULONG Size,
    _Out_ PBYTE *Plain,
    _Out_ PULONG PlainSize,
    _Out_ PULONG Consumed)
{
    SecBuffer Buffers[4];
    SecBufferDesc Desc;
    SECURITY_STATUS Status;
    ULONG Extra = 0;

    *Plain = NULL;
    *PlainSize = 0;
    *Consumed = 0;

    Buffers[0].BufferType = SECBUFFER_DATA;
    Buffers[0].cbBuffer = Size;
    Buffers[0].pvBuffer = Buffer;
    for (ULONG i = 1; i < 4; i++)
    {
        Buffers[i].BufferType = SECBUFFER_EMPTY;
        Buffers[i].cbBuffer = 0;
        Buffers[i].pvBuffer = NULL;
    }
    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = 4;
    Desc.pBuffers = Buffers;

    Status = DecryptMessage(&m_Context, &Desc, 0, NULL);
    if (Status == SEC_E_INCOMPLETE_MESSAGE)
        return S_FALSE;

    /* A close_notify from the peer ends the stream */
    if (Status == SEC_I_CONTEXT_EXPIRED)
        return E_ACCESSDENIED;

    if (Status != SEC_E_OK && Status != SEC_I_RENEGOTIATE)
        return Status;

    for (ULONG i = 1; i < 4; i++)
    {
        if (Buffers[i].BufferType == SECBUFFER_DATA)
        {
            *Plain = (PBYTE)Buffers[i].pvBuffer;
            *PlainSize = Buffers[i].cbBuffer;
        }
        else if (Buffers[i].BufferType == SECBUFFER_EXTRA)
        {
            Extra = Buffers[i].cbBuffer;
        }
    }
    *Consumed = Size - Extra;

    if (Status == SEC_I_RENEGOTIATE)
    {
        /* Renegotiation is only accepted when it needs no reply */
        PBYTE Output;
        ULONG OutputSize;
        ULONG Used;
        BOOL Done;
        HRESULT hr;

        hr = Accept(Buffer + Size - Extra, Extra, &Used, &Output, &OutputSize, &Done);
        FreeOutput(Output);
        if (hr != S_OK || OutputSize != 0)
            return E_UNEXPECTED;
        *Consumed = Size - Extra + Used;
    }

    return S_OK;
}

HRESULT
CRdpSecFilter::GetToken(
    _In_ ULONG Attribute,
    _Out_ PHANDLE Token)
{
    SecPkgContext_AccessToken Access;
    SECURITY_STATUS Status;

    *Token = NULL;
    if (!m_HaveContext)
        return SEC_E_INVALID_HANDLE;

    Access.AccessToken = NULL;
    Status = QueryContextAttributesW(&m_Context, Attribute, &Access);
    if (Status != SEC_E_OK)
        return Status;
    if (!Access.AccessToken)
        return SEC_E_NO_IMPERSONATION;

    if (!DuplicateHandle(GetCurrentProcess(),
                         Access.AccessToken,
                         GetCurrentProcess(),
                         Token,
                         0,
                         FALSE,
                         DUPLICATE_SAME_ACCESS))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    return S_OK;
}

HRESULT
CRdpSecFilter::GetCredentials(
    _Outptr_result_bytebuffer_(*Size) PBYTE *Creds,
    _Out_ PULONG Size)
{
    SecPkgContext_ClientCreds ClientCreds;
    SECURITY_STATUS Status;
    PBYTE Copy;

    *Creds = NULL;
    *Size = 0;
    if (!m_HaveContext)
        return SEC_E_INVALID_HANDLE;

    ZeroMemory(&ClientCreds, sizeof(ClientCreds));
    Status = QueryContextAttributesW(&m_Context, SECPKG_ATTR_CREDS_2, &ClientCreds);
    if (Status != SEC_E_OK)
        return Status;

    Copy = (PBYTE)LocalAlloc(LMEM_FIXED, ClientCreds.AuthBufferLen ? ClientCreds.AuthBufferLen : 1);
    if (!Copy)
    {
        SecureZeroMemory(ClientCreds.AuthBuffer, ClientCreds.AuthBufferLen);
        FreeContextBuffer(ClientCreds.AuthBuffer);
        return E_OUTOFMEMORY;
    }

    CopyMemory(Copy, ClientCreds.AuthBuffer, ClientCreds.AuthBufferLen);
    SecureZeroMemory(ClientCreds.AuthBuffer, ClientCreds.AuthBufferLen);
    FreeContextBuffer(ClientCreds.AuthBuffer);
    *Creds = Copy;
    *Size = ClientCreds.AuthBufferLen;
    return S_OK;
}
