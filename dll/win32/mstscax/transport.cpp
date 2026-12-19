#define SECURITY_WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sspi.h>
#include <schannel.h>
#include <credssp.h>
#include <wincred.h>
#include <wincrypt.h>
#include <cryptuiapi.h>
#include <strsafe.h>
#include "transport.h"
#include "avc.h"
#include "license.h"
#include "resource.h"

extern HINSTANCE Instance;

namespace Rdp
{
static void
Trace(
    _In_ PCWSTR Stage,
    _In_ HRESULT Status)
{
    WCHAR Text[128];
    StringCchPrintfW(Text, ARRAYSIZE(Text), L"mstscax: %s 0x%08lx\n", Stage, Status);
    OutputDebugStringW(Text);
}

static SCHANNEL_CRED
TlsSettings()
{
    SCHANNEL_CRED Settings = {};
    Settings.dwVersion = SCHANNEL_CRED_VERSION;
    Settings.dwFlags = SCH_CRED_NO_DEFAULT_CREDS;
    Settings.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    return Settings;
}

void
ReleaseCredentials(
    _Inout_ Attempt *Job)
{
    if (SecIsValidHandle(&Job->Credential))
    {
        FreeCredentialsHandle(&Job->Credential);
        SecInvalidateHandle(&Job->Credential);
    }
}

HRESULT
PrepareCredentials(
    _Inout_ Attempt *Job,
    _In_opt_ HWND Parent)
{
    SecInvalidateHandle(&Job->Credential);
    CREDUI_INFOW Info = {};
    Info.cbSize = sizeof(Info);
    Info.hwndParent = Parent;
    Info.pszCaptionText = L"Remote Desktop Connection";
    Info.pszMessageText = Job->Server;
    WCHAR Logon[CREDUI_MAX_USERNAME_LENGTH + 1] = {};
    WCHAR Password[CREDUI_MAX_PASSWORD_LENGTH + 1] = {};
    BOOL Save = FALSE;
    HRESULT Status = StringCchCopyW(Logon, ARRAYSIZE(Logon), Job->UserName);
    if (FAILED(Status))
        return Status;

    /* ReactOS CredUI prefixes unqualified names with the target. */
    DWORD Error = CredUIPromptForCredentialsW(&Info, Job->Server, NULL, 0,
                                              Logon, ARRAYSIZE(Logon),
                                              Password, ARRAYSIZE(Password), &Save,
                                              CREDUI_FLAGS_GENERIC_CREDENTIALS |
                                              CREDUI_FLAGS_ALWAYS_SHOW_UI |
                                              CREDUI_FLAGS_DO_NOT_PERSIST);
    Status = HRESULT_FROM_WIN32(Error);
    if (SUCCEEDED(Status) && WaitForSingleObject(Job->Cancel, 0) == WAIT_OBJECT_0)
        Status = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (SUCCEEDED(Status) && (!*Logon || Logon[lstrlenW(Logon) - 1] == L'\\'))
        Status = HRESULT_FROM_WIN32(ERROR_INVALID_ACCOUNT_NAME);
    Trace(L"CredUI", Status);
    if (SUCCEEDED(Status))
    {
        StringCchCopyW(Job->UserName, ARRAYSIZE(Job->UserName), Logon);
        SEC_WINNT_AUTH_IDENTITY_W Identity = {};
        PWSTR Name = wcschr(Logon, L'\\');
        if (Name)
        {
            Identity.Domain = (USHORT *)Logon;
            Identity.DomainLength = (ULONG)(Name - Logon);
            ++Name;
        }
        else
        {
            Name = Logon;
        }
        Identity.User = (USHORT *)Name;
        Identity.UserLength = lstrlenW(Name);
        Identity.Password = (USHORT *)Password;
        Identity.PasswordLength = lstrlenW(Password);
        Identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
        SCHANNEL_CRED Settings = TlsSettings();
        CREDSSP_CRED Credentials = {};
        Credentials.Type = CredsspSubmitBufferBoth;
        Credentials.pSchannelCred = &Settings;
        Credentials.pSpnegoCred = &Identity;
        TimeStamp Expiry;
        CredHandle Handle;
        /* TLS alone can proceed even if the CredSSP package is unavailable. */
        Job->CredentialStatus = AcquireCredentialsHandleW(NULL, (PWSTR)CREDSSP_NAME,
            SECPKG_CRED_OUTBOUND, NULL, &Credentials, NULL, NULL, &Handle, &Expiry);
        if (Job->CredentialStatus == SEC_E_OK)
            Job->Credential = Handle;
    }
    SecureZeroMemory(Password, sizeof(Password));
    SecureZeroMemory(Logon, sizeof(Logon));
    return Status;
}

static const WCHAR CertificateKey[] = L"Software\\ReactOS\\Terminal Server Client\\Certificates";

struct ServerWarning
{
    PCWSTR Name;
    PCCERT_CONTEXT Certificate;
    bool PublicMode;
    bool Changed;
    bool Remember;
};

static bool
RememberedCertificate(
    _In_z_ PCWSTR Address,
    _In_reads_(32) const BYTE *Digest,
    _Out_ bool *Changed)
{
    *Changed = false;
    HKEY Key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CertificateKey, 0, KEY_QUERY_VALUE, &Key))
        return false;
    BYTE Previous[32];
    DWORD Type, Size = sizeof(Previous);
    LONG Error = RegQueryValueExW(Key, Address, NULL, &Type, Previous, &Size);
    RegCloseKey(Key);
    if (Error || Type != REG_BINARY || Size != sizeof(Previous))
        return false;
    *Changed = memcmp(Previous, Digest, sizeof(Previous)) != 0;
    return !*Changed;
}

static void
RememberCertificate(
    _In_z_ PCWSTR Address,
    _In_reads_(32) const BYTE *Digest,
    _In_opt_ HWND Parent)
{
    HKEY Key;
    LONG Error = RegCreateKeyExW(HKEY_CURRENT_USER, CertificateKey, 0, NULL, 0,
                                 KEY_SET_VALUE, NULL, &Key, NULL);
    if (!Error)
    {
        Error = RegSetValueExW(Key, Address, 0, REG_BINARY, Digest, 32);
        RegCloseKey(Key);
    }
    if (Error)
    {
        Trace(L"Save certificate decision", HRESULT_FROM_WIN32(Error));
        MessageBoxW(Parent, L"Your choice could not be saved. You will be asked again next time.",
                    L"Remote Desktop Connection", MB_ICONWARNING);
    }
}

static INT_PTR
CALLBACK
VerifyDialog(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Value)
{
    if (Message == WM_INITDIALOG)
    {
        ServerWarning *Warning = (ServerWarning *)Value;
        SetWindowLongPtrW(Window, DWLP_USER, Value);
        SetDlgItemTextW(Window, IDC_SERVER_NAME, Warning->Name);
        WCHAR Subject[512] = {};
        CertGetNameStringW(Warning->Certificate, CERT_NAME_DNS_TYPE, 0, NULL,
                           Subject, ARRAYSIZE(Subject));
        SetDlgItemTextW(Window, IDC_CERT_NAME, *Subject ? Subject : L"Unavailable");
        if (Warning->Changed)
        {
            SetDlgItemTextW(Window, IDC_CERT_ERROR,
                            L"The certificate has changed since you last accepted it. "
                            L"Its issuer is untrusted. Verify the new certificate before connecting.");
        }
        if (Warning->PublicMode)
            EnableWindow(GetDlgItem(Window, IDC_REMEMBER), FALSE);
        SetFocus(GetDlgItem(Window, IDNO));
        return FALSE;
    }
    if (Message == WM_CLOSE || (Message == WM_COMMAND &&
        (LOWORD(Param) == IDCANCEL || LOWORD(Param) == IDNO)))
    {
        EndDialog(Window, IDNO);
        return TRUE;
    }
    if (Message != WM_COMMAND)
        return FALSE;

    ServerWarning *Warning = (ServerWarning *)GetWindowLongPtrW(Window, DWLP_USER);
    if (!Warning)
        return FALSE;
    if (LOWORD(Param) == IDC_VIEW_CERT)
    {
        CRYPTUI_VIEWCERTIFICATE_STRUCTW View = {};
        View.dwSize = sizeof(View);
        View.hwndParent = Window;
        View.dwFlags = CRYPTUI_DISABLE_ADDTOSTORE | CRYPTUI_DISABLE_EDITPROPERTIES;
        View.pCertContext = Warning->Certificate;
        if (!CryptUIDlgViewCertificateW(&View, NULL))
        {
            MessageBoxW(Window, L"The certificate viewer could not be opened.",
                        L"Remote Desktop Connection", MB_ICONERROR);
        }
        return TRUE;
    }
    if (LOWORD(Param) != IDYES)
        return FALSE;

    Warning->Remember = !Warning->PublicMode && IsDlgButtonChecked(Window, IDC_REMEMBER) == BST_CHECKED;
    EndDialog(Window, IDYES);
    return TRUE;
}

static HRESULT
CheckChain(
    _In_ PCCERT_CONTEXT Certificate,
    _In_ PWSTR Server,
    _In_opt_ HCERTCHAINENGINE Engine,
    _Out_opt_ bool *SelfSigned)
{
    if (SelfSigned)
        *SelfSigned = false;
    CERT_CHAIN_PARA Parameters = {};
    Parameters.cbSize = sizeof(Parameters);
    LPSTR Usage = (LPSTR)szOID_PKIX_KP_SERVER_AUTH;
    Parameters.RequestedUsage.Usage.cUsageIdentifier = 1;
    Parameters.RequestedUsage.Usage.rgpszUsageIdentifier = &Usage;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    if (!CertGetCertificateChain(Engine, Certificate, NULL, Certificate->hCertStore,
                                 &Parameters, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, NULL, &Chain))
    {
        DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : SEC_E_CERT_UNKNOWN;
    }

    SSL_EXTRA_CERT_CHAIN_POLICY_PARA Ssl = {};
    Ssl.cbSize = sizeof(Ssl);
    Ssl.dwAuthType = AUTHTYPE_SERVER;
    Ssl.pwszServerName = Server;
    CERT_CHAIN_POLICY_PARA Policy = {};
    Policy.cbSize = sizeof(Policy);
    Policy.pvExtraPolicyPara = &Ssl;
    CERT_CHAIN_POLICY_STATUS Result = {};
    Result.cbSize = sizeof(Result);
    BOOL Checked = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, Chain, &Policy, &Result);
    DWORD Error = Checked ? Result.dwError : GetLastError();
    if (Checked && SelfSigned && Error == (DWORD)CERT_E_UNTRUSTEDROOT &&
        Chain->TrustStatus.dwErrorStatus == CERT_TRUST_IS_UNTRUSTED_ROOT &&
        Chain->cChain == 1 && Chain->rgpChain[0]->cElement == 1)
    {
        PCERT_CHAIN_ELEMENT Leaf = Chain->rgpChain[0]->rgpElement[0];
        *SelfSigned = (Leaf->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED) != 0;
    }
    if (Engine && Checked && !Error && Chain->TrustStatus.dwErrorStatus)
        Error = CERT_E_UNTRUSTEDROOT;
    CertFreeCertificateChain(Chain);
    if (Error)
        return HRESULT_FROM_WIN32(Error);
    return Checked ? S_OK : SEC_E_CERT_UNKNOWN;
}

struct CertificateDecision
{
    WCHAR Address[272];
    BYTE Digest[32];
    bool Remember;
};

static HRESULT
VerifyPeer(
    _In_ PCCERT_CONTEXT Certificate,
    _In_ Attempt *Job,
    _Inout_ CertificateDecision *Decision)
{
    bool SelfSigned;
    HRESULT Status = CheckChain(Certificate, Job->Server, NULL, &SelfSigned);
    if (!SelfSigned || !Job->WarnOnUntrusted)
        return Status;

    /* Only the untrusted issuer may be accepted. */
    HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    if (!Store)
        return Status;
    CERT_CHAIN_ENGINE_CONFIG Config = {};
    Config.cbSize = sizeof(Config);
    Config.hExclusiveRoot = Store;
    HCERTCHAINENGINE Engine;
    if (CertAddCertificateContextToStore(Store, Certificate, CERT_STORE_ADD_NEW, NULL) &&
        CertCreateCertificateChainEngine(&Config, &Engine))
    {
        Status = CheckChain(Certificate, Job->Server, Engine, NULL);
        CertFreeCertificateChainEngine(Engine);
    }
    CertCloseStore(Store, 0);
    if (FAILED(Status))
        return Status;

    if (WaitForSingleObject(Job->Cancel, 0) != WAIT_TIMEOUT)
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    ServerWarning Warning = {Job->Server, Certificate, Job->PublicMode, false, false};
    if (!Job->PublicMode)
    {
        Status = StringCchPrintfW(Decision->Address, ARRAYSIZE(Decision->Address),
                                  L"[%s]:%ld", Job->Server, Job->Port);
        if (FAILED(Status))
            return SEC_E_CERT_UNKNOWN;
        if (RememberedCertificate(Decision->Address, Decision->Digest, &Warning.Changed))
            return S_OK;
    }

    INT_PTR Result = DialogBoxParamW(Instance, MAKEINTRESOURCEW(IDD_VERIFY_SERVER),
                                     Job->Parent, VerifyDialog, (LPARAM)&Warning);
    if (Result == IDNO || Result == IDCANCEL || WaitForSingleObject(Job->Cancel, 0) != WAIT_TIMEOUT)
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (Result != IDYES)
        return CERT_E_UNTRUSTEDROOT;
    Decision->Remember = Warning.Remember && !Job->PublicMode;
    return S_OK;
}

class Transport
{
    Attempt *Job;
    SOCKET Socket;
    CredHandle Credential;
    CtxtHandle Context;
    SecPkgContext_StreamSizes Sizes;
    BYTE Incoming[131072];
    ULONG Pending;
    LicenseClient Licensing;
    MediaDecoder Video;
    Graphics Display;
    BYTE Plain[81920];
    ULONG Ready;
    BYTE Output[65536];

    HRESULT DrainInput()
    {
        for (ULONG Index = 0; Index < ARRAYSIZE(Job->Queue); ++Index)
        {
            EnterCriticalSection(&Job->Lock);
            if (!Job->Count)
            {
                LeaveCriticalSection(&Job->Lock);
                break;
            }
            Input Event = Job->Queue[Job->Head];
            Job->Head = (Job->Head + 1) % ARRAYSIZE(Job->Queue);
            Job->Count -= 1;
            LeaveCriticalSection(&Job->Lock);

            Packet Buffer;
            if (!Job->State.WriteInput(Event, &Buffer))
            {
                if (Event.Type == 0x9000)
                    continue;
                return E_UNEXPECTED;
            }
            HRESULT Status = SendPacket(Buffer);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    HRESULT
    Wait(
        _In_ bool Writing)
    {
        DWORD Started = GetTickCount();
        while ((!Writing && Job->Connected) || GetTickCount() - Started < 30000)
        {
            if (WaitForSingleObject(Job->Cancel, 0) != WAIT_TIMEOUT)
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (!Writing && Job->Connected)
            {
                HRESULT Status = DrainInput();
                if (FAILED(Status))
                    return Status;
            }
            fd_set Set, Errors;
            FD_ZERO(&Set);
            FD_SET(Socket, &Set);
            Errors = Set;
            timeval Timeout = {0, Job->Connected ? 15000L : 100000L};
            int Result = select(0, Writing ? NULL : &Set, Writing ? &Set : NULL, &Errors, &Timeout);
            if (Result == SOCKET_ERROR)
                return HRESULT_FROM_WIN32(WSAGetLastError());
            if (Result)
            {
                int Error = 0;
                int Length = sizeof(Error);
                if (getsockopt(Socket, SOL_SOCKET, SO_ERROR, (char *)&Error, &Length))
                    return HRESULT_FROM_WIN32(WSAGetLastError());
                return HRESULT_FROM_WIN32(Error);
            }
        }
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }

    HRESULT Open()
    {
        ADDRINFOW Hints = {};
        Hints.ai_socktype = SOCK_STREAM;
        Hints.ai_protocol = IPPROTO_TCP;
        PADDRINFOW Addresses = NULL;
        WCHAR Service[6];
        HRESULT Format = StringCchPrintfW(Service, ARRAYSIZE(Service), L"%ld", Job->Port);
        if (FAILED(Format))
            return Format;
        int Error = GetAddrInfoW(Job->Server, Service, &Hints, &Addresses);
        if (Error)
            return HRESULT_FROM_WIN32(Error);
        HRESULT Status = HRESULT_FROM_WIN32(WSAEHOSTUNREACH);
        for (PADDRINFOW Address = Addresses; Address; Address = Address->ai_next)
        {
            if (WaitForSingleObject(Job->Cancel, 0) != WAIT_TIMEOUT)
            {
                Status = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                break;
            }
            Socket = socket(Address->ai_family, SOCK_STREAM, IPPROTO_TCP);
            if (Socket == INVALID_SOCKET)
            {
                Status = HRESULT_FROM_WIN32(WSAGetLastError());
                continue;
            }
            u_long NonBlocking = 1;
            if (ioctlsocket(Socket, FIONBIO, &NonBlocking))
                Status = HRESULT_FROM_WIN32(WSAGetLastError());
            else if (!connect(Socket, Address->ai_addr, (int)Address->ai_addrlen))
                Status = S_OK;
            else
            {
                Error = WSAGetLastError();
                Status = Error == WSAEWOULDBLOCK ? Wait(true) : HRESULT_FROM_WIN32(Error);
            }
            if (SUCCEEDED(Status))
                break;
            closesocket(Socket);
            Socket = INVALID_SOCKET;
        }
        FreeAddrInfoW(Addresses);
        return Status;
    }

    HRESULT
    Send(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size)
    {
        while (Size)
        {
            HRESULT Status = Wait(true);
            if (FAILED(Status))
                return Status;
            int Sent = send(Socket, (const char *)Data, Size, 0);
            if (Sent == SOCKET_ERROR)
            {
                int Error = WSAGetLastError();
                if (Error == WSAEWOULDBLOCK)
                    continue;
                return HRESULT_FROM_WIN32(Error);
            }
            if (!Sent)
                return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
            Data += Sent;
            Size -= Sent;
        }
        return S_OK;
    }

    HRESULT
    Receive(
        _In_ ULONG Limit)
    {
        if (Pending >= Limit || Limit > sizeof(Incoming))
            return SEC_E_INVALID_TOKEN;
        for (;;)
        {
            HRESULT Status = Wait(false);
            if (FAILED(Status))
                return Status;
            int Bytes = recv(Socket, (char *)Incoming + Pending, Limit - Pending, 0);
            if (!Bytes)
                return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
            if (Bytes > 0)
            {
                Pending += Bytes;
                return S_OK;
            }
            int Error = WSAGetLastError();
            if (Error != WSAEWOULDBLOCK)
                return HRESULT_FROM_WIN32(Error);
        }
    }

    HRESULT
    Retain(
        _In_reads_(Count) SecBuffer *Buffers,
        _In_ ULONG Count)
    {
        ULONG Extra = 0;
        for (ULONG Index = 0; Index < Count; ++Index)
        {
            if (Buffers[Index].BufferType == SECBUFFER_EXTRA)
                Extra = Buffers[Index].cbBuffer;
        }
        if (Extra && Extra >= Pending)
            return SEC_E_INVALID_TOKEN;
        if (Extra)
            MoveMemory(Incoming, Incoming + Pending - Extra, Extra);
        Pending = Extra;
        return S_OK;
    }

    HRESULT Secure()
    {
        bool Nla = Job->State.Selected != Tls;
        WCHAR Target[272];
        SCHANNEL_CRED Settings = TlsSettings();
        TimeStamp Expiry;
        ULONG Flags = ISC_REQ_STREAM | ISC_REQ_CONFIDENTIALITY |
                      ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT;
        HRESULT Status;
        if (Nla)
        {
            Status = StringCchPrintfW(Target, ARRAYSIZE(Target), L"TERMSRV/%s", Job->Server);
            if (SUCCEEDED(Status))
            {
                Status = Job->CredentialStatus;
                Credential = Job->Credential;
                SecInvalidateHandle(&Job->Credential);
            }
            Flags |= ISC_REQ_DELEGATE;
            if (!Job->WarnOnUntrusted)
                Flags |= ISC_REQ_MUTUAL_AUTH;
        }
        else
        {
            ReleaseCredentials(Job);
            StringCchCopyW(Target, ARRAYSIZE(Target), Job->Server);
            Status = AcquireCredentialsHandleW(NULL, (PWSTR)SCHANNEL_NAME_W,
                                               SECPKG_CRED_OUTBOUND, NULL, &Settings,
                                               NULL, NULL, &Credential, &Expiry);
        }
        Trace(L"Acquire credentials", Status);
        if (Status != SEC_E_OK)
            return FAILED(Status) ? Status : SEC_E_INTERNAL_ERROR;

        bool First = true;
        bool Verified = false;
        CertificateDecision Decision = {};
        for (ULONG Round = 0; Round < 128; ++Round)
        {
            if (!First && !Pending)
            {
                Status = Receive(sizeof(Incoming));
                if (FAILED(Status))
                    return Status;
            }

            SecBuffer Input[2] = {{Pending, SECBUFFER_TOKEN, Incoming}, {0, SECBUFFER_EMPTY, NULL}};
            SecBuffer Token = {sizeof(Output), SECBUFFER_TOKEN, Output};
            SecBufferDesc In = {SECBUFFER_VERSION, ARRAYSIZE(Input), Input};
            SecBufferDesc Out = {SECBUFFER_VERSION, 1, &Token};
            ULONG Attributes = 0;
            SECURITY_STATUS Result = InitializeSecurityContextW(
                &Credential, First ? NULL : &Context, Target, Flags, 0,
                SECURITY_NATIVE_DREP, First ? NULL : &In, 0, &Context, &Out, &Attributes, &Expiry);
            if (!First && Result == SEC_E_INCOMPLETE_MESSAGE)
            {
                Status = Receive(sizeof(Incoming));
                if (FAILED(Status))
                    return Status;
                continue;
            }
            if (Result != SEC_E_OK && Result != SEC_I_CONTINUE_NEEDED)
            {
                Trace(L"InitializeSecurityContext", Result);
                return FAILED(Result) ? Result : SEC_E_UNSUPPORTED_FUNCTION;
            }
            First = false;
            Status = Retain(Input, ARRAYSIZE(Input));
            if (FAILED(Status))
                return Status;

            if (!Verified || (Nla && Job->WarnOnUntrusted))
            {
                PCCERT_CONTEXT Peer = NULL;
                Status = QueryContextAttributesW(&Context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &Peer);
                if (Status == SEC_E_OK && Peer)
                {
                    if (!Verified)
                    {
                        if (Job->WarnOnUntrusted && !CertificateDigest(Peer, Decision.Digest))
                            Status = SEC_E_CERT_UNKNOWN;
                        else
                            Status = VerifyPeer(Peer, Job, &Decision);
                        Trace(L"Certificate", Status);
                    }
                    else
                    {
                        /* Consent belongs to the certificate from this handshake. */
                        BYTE Current[32];
                        if (!CertificateDigest(Peer, Current) ||
                            memcmp(Current, Decision.Digest, sizeof(Current)))
                        {
                            Status = SEC_E_WRONG_PRINCIPAL;
                        }
                    }
                    CertFreeCertificateContext(Peer);
                    if (FAILED(Status))
                        return Status;
                    Verified = true;
                }
                else if (Verified || Result == SEC_E_OK || (Nla && Status != SEC_E_INVALID_HANDLE &&
                         Status != SEC_E_NO_CREDENTIALS && Status != SEC_E_OUT_OF_SEQUENCE))
                {
                    Trace(L"Query remote certificate", Status);
                    return FAILED(Status) ? Status : SEC_E_CERT_UNKNOWN;
                }
            }
            if (Token.cbBuffer)
            {
                if (Token.cbBuffer > sizeof(Output) || Token.pvBuffer != Output)
                    return SEC_E_INVALID_TOKEN;
                Status = Send(Output, Token.cbBuffer);
                if (FAILED(Status))
                    return Status;
            }
            if (Result == SEC_E_OK)
            {
                Status = QueryContextAttributesW(&Context, SECPKG_ATTR_STREAM_SIZES, &Sizes);
                if (Status != SEC_E_OK)
                    return FAILED(Status) ? Status : SEC_E_INTERNAL_ERROR;
                if (Decision.Remember && WaitForSingleObject(Job->Cancel, 0) == WAIT_TIMEOUT)
                    RememberCertificate(Decision.Address, Decision.Digest, Job->Parent);
                return S_OK;
            }
        }
        return SEC_E_INVALID_TOKEN;
    }

    template<class T>
    HRESULT
    SendPacket(
        _In_ const T &Buffer)
    {
        if (Buffer.Size > Sizes.cbMaximumMessage ||
            Sizes.cbHeader > sizeof(Output) - Buffer.Size ||
            Sizes.cbTrailer > sizeof(Output) - Buffer.Size - Sizes.cbHeader)
        {
            return SEC_E_BUFFER_TOO_SMALL;
        }
        BYTE *Body = Output + Sizes.cbHeader;
        CopyMemory(Body, Buffer.Data, Buffer.Size);
        SecBuffer Parts[] =
        {
            {Sizes.cbHeader, SECBUFFER_STREAM_HEADER, Output},
            {Buffer.Size, SECBUFFER_DATA, Body},
            {Sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, Body + Buffer.Size},
            {0, SECBUFFER_EMPTY, NULL}
        };
        SecBufferDesc Message = {SECBUFFER_VERSION, ARRAYSIZE(Parts), Parts};
        HRESULT Status = EncryptMessage(&Context, 0, &Message, 0);
        if (Status != SEC_E_OK)
            return FAILED(Status) ? Status : SEC_E_INTERNAL_ERROR;
        for (ULONG Index = 0; Index < 3; ++Index)
        {
            Status = Send((BYTE *)Parts[Index].pvBuffer, Parts[Index].cbBuffer);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    HRESULT
    Fill(
        _In_ ULONG Needed)
    {
        while (Ready < Needed)
        {
            if (!Pending)
            {
                HRESULT Status = Receive(sizeof(Incoming));
                if (FAILED(Status))
                    return Status;
            }
            SecBuffer Parts[4] = {{Pending, SECBUFFER_DATA, Incoming}};
            SecBufferDesc Message = {SECBUFFER_VERSION, ARRAYSIZE(Parts), Parts};
            HRESULT Status = DecryptMessage(&Context, &Message, 0, NULL);
            if (Status == SEC_E_INCOMPLETE_MESSAGE)
            {
                Status = Receive(sizeof(Incoming));
                if (FAILED(Status))
                    return Status;
                continue;
            }
            if (Status != SEC_E_OK)
                return FAILED(Status) ? Status : SEC_E_CONTEXT_EXPIRED;
            for (ULONG Index = 0; Index < ARRAYSIZE(Parts); ++Index)
            {
                if (Parts[Index].BufferType != SECBUFFER_DATA)
                    continue;
                ULONG Size = Parts[Index].cbBuffer;
                if (Size > sizeof(Plain) - Ready)
                    return SEC_E_BUFFER_TOO_SMALL;
                CopyMemory(Plain + Ready, Parts[Index].pvBuffer, Size);
                Ready += Size;
            }
            Status = Retain(Parts, ARRAYSIZE(Parts));
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    HRESULT
    ReadPacket(
        _In_z_ PCWSTR Stage)
    {
        Connection &State = Job->State;
        HRESULT Status = Fill(4);
        if (FAILED(Status))
            return Status;
        ULONG Length = State.Next == Authorization ? 4 : FrameSize(Plain, Ready);
        if (!Length)
        {
            StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                             L"%s received an invalid frame header (%lu bytes buffered).", Stage, Ready);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        Status = Fill(Length);
        if (FAILED(Status))
            return Status;
        EnterCriticalSection(&Job->Lock);
        bool Accepted = State.Read(Plain, Length);
        LeaveCriticalSection(&Job->Lock);
        if (!Accepted)
        {
            if (State.ErrorInfo)
            {
                if (State.ErrorInfo == 0x10ea)
                {
                    StringCchCopyW(Job->Detail, ARRAYSIZE(Job->Detail),
                                   L"The server rejected the client capabilities in Confirm Active "
                                   L"(RDP error 0x000010EA).");
                    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
                }
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"The server ended the connection during %s (RDP error 0x%08lX).",
                                 Stage, State.ErrorInfo);
                return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
            }
            if (State.Display && State.Display->WaveletError)
            {
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"RemoteFX Progressive failed at %s (context %lu, block 0x%04X).",
                                 State.Display->WaveletError, State.Display->WaveletId,
                                 State.Display->WaveletBlock);
            }
            else if (FAILED(State.WriteStatus))
            {
                PCWSTR Layer = State.Display ? State.Display->ClearStage : NULL;
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"RDPGFX could not write surface %u (codec 0x%X, format 0x%02X, "
                                 L"%lu bytes).\r\nRectangle (%u, %u) to (%u, %u).%s%s",
                                 State.SurfaceId, State.WriteCodec, State.SurfaceFormat, State.WriteSize,
                                 State.WriteRect[0], State.WriteRect[1], State.WriteRect[2], State.WriteRect[3],
                                 Layer ? L"\r\nClearCodec failed while decoding " : L"", Layer ? Layer : L"");
                return State.WriteStatus;
            }
            else if (State.CacheError)
            {
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"RDPGFX cache command 0x%lX failed at slot %u. %s",
                                 State.UpdateCode, State.CacheSlot, State.CacheError);
            }
            else if (State.SurfaceError)
            {
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"RDPGFX could not create surface %u (%u x %u, format 0x%02X). %s",
                                 State.SurfaceId, State.SurfaceWidth, State.SurfaceHeight,
                                 State.SurfaceFormat, State.SurfaceError);
            }
            else if (State.UpdateStage)
            {
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"%s rejected update 0x%lX (%lu bytes).",
                                 State.UpdateStage, State.UpdateCode, Length);
            }
            else if (State.DataType)
            {
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"%s rejected RDP data type %u (%lu bytes).", Stage, State.DataType, Length);
            }
            else
            {
                StringCchPrintfW(Job->Detail, ARRAYSIZE(Job->Detail),
                                 L"%s rejected a packet of %lu bytes.", Stage, Length);
            }
            return HRESULT_FROM_WIN32(State.Failure ? ERROR_ACCESS_DENIED : ERROR_INVALID_DATA);
        }
        if (State.LicenseData)
        {
            PCCERT_CONTEXT Peer = NULL;
            BYTE Type = State.LicenseData[0];
            if (Type == 1)
                QueryContextAttributesW(&Context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &Peer);
            Status = Licensing.Process(State, Job->Server, Job->UserName, Peer);
            if (Peer)
                CertFreeCertificateContext(Peer);
            State.LicenseData = NULL;
            State.LicenseSize = 0;
            if (Licensing.Send)
            {
                HRESULT Sent = SendPacket(Licensing.Reply);
                if (FAILED(Sent))
                    return Sent;
            }
            PCWSTR Action = Type == 1 ? L"License request" : Type == 2 ? L"Platform challenge" :
                           Type == 3 ? L"New license" : Type == 4 ? L"License upgrade" :
                           L"License recovery";
            Trace(Action, Status);
            if (FAILED(Status))
                return Status;
        }
        else if (State.Next == DemandActive)
        {
            Licensing.Clear();
        }
        Ready -= Length;
        MoveMemory(Plain, Plain + Length, Ready);
        return S_OK;
    }

    HRESULT Negotiate()
    {
        Packet Buffer;
        if (!Job->State.Write(&Buffer))
            return E_UNEXPECTED;
        HRESULT Status = Send(Buffer.Data, Buffer.Size);
        if (FAILED(Status))
            return Status;
        while (Pending < 4)
        {
            Status = Receive(4);
            if (FAILED(Status))
                return Status;
        }
        ULONG Size = FrameSize(Incoming, Pending);
        if (Size != 19)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        while (Pending < Size)
        {
            Status = Receive(Size);
            if (FAILED(Status))
                return Status;
        }
        Pending = 0;
        if (!Job->State.Read(Incoming, Size))
            return HRESULT_FROM_WIN32(ERROR_CONNECTION_REFUSED);
        return S_OK;
    }

public:
    explicit
    Transport(
        _In_ Attempt *AttemptData) :
        Job(AttemptData), Socket(INVALID_SOCKET), Pending(0), Ready(0)
    {
        ZeroMemory(&Display, sizeof(Display));
        Display.Video = &Video;
        Job->State.Display = &Display;
        SecInvalidateHandle(&Credential);
        SecInvalidateHandle(&Context);
    }

    ~Transport()
    {
        if (Socket != INVALID_SOCKET)
            closesocket(Socket);
        if (SecIsValidHandle(&Context))
            DeleteSecurityContext(&Context);
        if (SecIsValidHandle(&Credential))
            FreeCredentialsHandle(&Credential);
        EnterCriticalSection(&Job->Lock);
        Job->State.Display = NULL;
        LeaveCriticalSection(&Job->Lock);
        Display.Release();
        SecureZeroMemory(&Display, sizeof(Display));
        SecureZeroMemory(Incoming, sizeof(Incoming));
        SecureZeroMemory(Output, sizeof(Output));
        SecureZeroMemory(Plain, sizeof(Plain));
    }

    HRESULT Run()
    {
        HRESULT Status = Open();
        Trace(L"TCP", Status);
        if (FAILED(Status))
            return Status;
        Status = Negotiate();
        Trace(L"X.224", Status);
        if (FAILED(Status))
            return Status;
        Connection &State = Job->State;
        Status = Secure();
        Trace(State.Selected == Tls ? L"TLS" : L"TLS and CredSSP", Status);
        if (FAILED(Status))
            return Status;
        if (!State.SecurityComplete())
            return E_UNEXPECTED;

        static PCWSTR const Names[] =
        {
            L"Request", L"Security", L"Early authorization", L"MCS connect",
            L"Erect domain", L"Attach user", L"Join user", L"Join global", L"Join drdynvc",
            L"Client info", L"Licensing", L"Demand Active", L"Confirm Active",
            L"Synchronize", L"Cooperate", L"Request control", L"Font list",
            L"Server synchronize", L"Server cooperate", L"Granted control", L"Font map"
        };
        while (State.Next < Active)
        {
            Step Current = State.Next;
            if (!State.Awaiting)
            {
                Packet Buffer;
                if (!State.Write(&Buffer))
                    return E_UNEXPECTED;
                Status = SendPacket(Buffer);
            }
            if (SUCCEEDED(Status) && State.Awaiting && State.Next == Current)
                Status = ReadPacket(Names[Current]);
            if (Current != License || State.Next != License || FAILED(Status))
                Trace(Names[Current], Status);
            if (FAILED(Status))
                return Status;
        }
        if (State.Next != Active)
            return E_UNEXPECTED;
        SIZE_T Bytes = (SIZE_T)State.Width * State.Height * sizeof(*State.Pixels);
        State.Pixels = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Bytes);
        if (!State.Pixels)
            return E_OUTOFMEMORY;
        State.OwnsPixels = true;
        Trace(L"Share active", S_OK);
        InterlockedExchange(&Job->Connected, 1);
        while (State.Next == Active)
        {
            Status = DrainInput();
            if (FAILED(Status))
                return Status;
            ULONG Previous = State.Generation;
            Status = ReadPacket(L"Desktop update");
            if (FAILED(Status))
                return Status;
            while (Display.Reply)
            {
                BYTE Command = Display.Reply;
                Packet Reply;
                if (!State.WriteReply(&Reply))
                    return E_UNEXPECTED;
                Status = SendPacket(Reply);
                if (Command != 13 || Display.Decoded == 1)
                {
                    PCWSTR Action = Command == 5 ? L"drdynvc capabilities" :
                                    Command == 1 ? L"Graphics channel" :
                                    Command == 3 ? L"Input channel" :
                                    Command == 4 ? L"Touch ready" :
                                    Command == 18 ? L"Graphics capabilities" :
                                    Command == 13 ? L"First frame acknowledgment" : L"Decline channel";
                    Trace(Action, Status);
                }
                if (FAILED(Status))
                    return Status;
            }
            if (!Previous && State.Generation)
                Trace(L"First bitmap", S_OK);
        }
        return S_OK;
    }
};

DWORD
WINAPI
RunConnection(
    _In_ LPVOID Argument)
{
    Attempt *Job = (Attempt *)Argument;
    WSADATA Data;
    int Error = WSAStartup(MAKEWORD(2, 2), &Data);
    HRESULT Status = HRESULT_FROM_WIN32(Error);
    if (!Error)
    {
        Transport *Client = new Transport(Job);
        Status = Client ? Client->Run() : E_OUTOFMEMORY;
        delete Client;
        WSACleanup();
    }
    ReleaseCredentials(Job);
    Trace(L"Connection ended", Status);
    Job->Result = Status;
    return 0;
}
}
