/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     In-process TLS client and server over Schannel
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <schannel.h>

#define TEST_CONTAINER L"ReactOS schannel apitest"
#define TEST_SUBJECT   L"CN=schannel.apitest.reactos.org"

#define CLIENT_FLAGS (ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_CONFIDENTIALITY | ISC_REQ_SEQUENCE_DETECT | \
                      ISC_REQ_REPLAY_DETECT | ISC_REQ_STREAM | ISC_REQ_MANUAL_CRED_VALIDATION)
#define SERVER_FLAGS (ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_CONFIDENTIALITY | ASC_REQ_SEQUENCE_DETECT | \
                      ASC_REQ_REPLAY_DETECT | ASC_REQ_STREAM | ASC_REQ_EXTENDED_ERROR)

typedef struct _TEST_PIPE
{
    BYTE Data[0x10000];
    ULONG Size;
} TEST_PIPE, *PTEST_PIPE;

static
PCCERT_CONTEXT
CreateTestCertificate(
    _Out_ HCRYPTPROV *Prov)
{
    CRYPT_KEY_PROV_INFO KeyInfo = { 0 };
    CERT_NAME_BLOB Subject = { 0 };
    PCCERT_CONTEXT Cert = NULL;
    HCRYPTKEY Key;
    BYTE Encoded[256];

    *Prov = 0;
    CryptAcquireContextW(Prov, TEST_CONTAINER, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
    if (!CryptAcquireContextW(Prov, TEST_CONTAINER, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET))
    {
        skip("CryptAcquireContextW failed with %lu\n", GetLastError());
        *Prov = 0;
        return NULL;
    }

    if (!CryptGenKey(*Prov, AT_KEYEXCHANGE, (2048 << 16) | CRYPT_EXPORTABLE, &Key))
    {
        skip("CryptGenKey failed with %lu\n", GetLastError());
        return NULL;
    }
    CryptDestroyKey(Key);

    Subject.pbData = Encoded;
    Subject.cbData = sizeof(Encoded);
    if (!CertStrToNameW(X509_ASN_ENCODING, TEST_SUBJECT, CERT_X500_NAME_STR, NULL,
                        Subject.pbData, &Subject.cbData, NULL))
    {
        skip("CertStrToNameW failed with %lu\n", GetLastError());
        return NULL;
    }

    KeyInfo.pwszContainerName = TEST_CONTAINER;
    KeyInfo.pwszProvName = MS_ENH_RSA_AES_PROV_W;
    KeyInfo.dwProvType = PROV_RSA_AES;
    KeyInfo.dwKeySpec = AT_KEYEXCHANGE;

    Cert = CertCreateSelfSignCertificate(*Prov, &Subject, 0, &KeyInfo, NULL, NULL, NULL, NULL);
    if (!Cert)
        skip("CertCreateSelfSignCertificate failed with %lu\n", GetLastError());
    return Cert;
}

static
VOID
DeleteTestCertificate(
    _In_opt_ PCCERT_CONTEXT Cert,
    _In_ HCRYPTPROV Prov)
{
    HCRYPTPROV Delete;

    if (Cert)
        CertFreeCertificateContext(Cert);
    if (Prov)
        CryptReleaseContext(Prov, 0);
    CryptAcquireContextW(&Delete, TEST_CONTAINER, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
}

static
SECURITY_STATUS
AcquireTestCredentials(
    _In_opt_ PCCERT_CONTEXT Cert,
    _In_ BOOLEAN Server,
    _Out_ PCredHandle Cred)
{
    SCHANNEL_CRED Data = { 0 };
    TimeStamp Expiry;

    Data.dwVersion = SCHANNEL_CRED_VERSION;
    if (Server)
    {
        Data.cCreds = 1;
        Data.paCred = &Cert;
        Data.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
    }
    else
    {
        Data.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
        Data.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS;
    }

    return AcquireCredentialsHandleW(NULL, UNISP_NAME_W,
                                     Server ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND,
                                     NULL, &Data, NULL, NULL, Cred, &Expiry);
}

static
VOID
PipeWrite(
    _Inout_ PTEST_PIPE Pipe,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    ok(Pipe->Size + Size <= sizeof(Pipe->Data), "Pipe overflow\n");
    if (Pipe->Size + Size > sizeof(Pipe->Data))
        return;
    CopyMemory(Pipe->Data + Pipe->Size, Data, Size);
    Pipe->Size += Size;
}

/* Keeps only the bytes SSPI reported as unused */
static
VOID
PipeKeepExtra(
    _Inout_ PTEST_PIPE Pipe,
    _In_ PSecBuffer Extra)
{
    if (Extra->BufferType == SECBUFFER_EXTRA && Extra->cbBuffer)
    {
        MoveMemory(Pipe->Data, Pipe->Data + Pipe->Size - Extra->cbBuffer, Extra->cbBuffer);
        Pipe->Size = Extra->cbBuffer;
    }
    else if (Extra->BufferType != SECBUFFER_MISSING)
    {
        Pipe->Size = 0;
    }
}

static
SECURITY_STATUS
ClientStep(
    _In_ PCredHandle Cred,
    _Inout_ PCtxtHandle Ctx,
    _In_ BOOLEAN First,
    _Inout_ PTEST_PIPE In,
    _Inout_ PTEST_PIPE Out)
{
    SecBuffer InBuf[2], OutBuf[1];
    SecBufferDesc InDesc = { SECBUFFER_VERSION, 2, InBuf };
    SecBufferDesc OutDesc = { SECBUFFER_VERSION, 1, OutBuf };
    SECURITY_STATUS Status;
    ULONG Attr = 0;

    InBuf[0].BufferType = SECBUFFER_TOKEN;
    InBuf[0].pvBuffer = In->Data;
    InBuf[0].cbBuffer = In->Size;
    InBuf[1].BufferType = SECBUFFER_EMPTY;
    InBuf[1].pvBuffer = NULL;
    InBuf[1].cbBuffer = 0;
    OutBuf[0].BufferType = SECBUFFER_TOKEN;
    OutBuf[0].pvBuffer = NULL;
    OutBuf[0].cbBuffer = 0;

    Status = InitializeSecurityContextW(Cred, First ? NULL : Ctx, L"schannel.apitest.reactos.org",
                                        CLIENT_FLAGS, 0, 0, First ? NULL : &InDesc, 0,
                                        Ctx, &OutDesc, &Attr, NULL);

    if (OutBuf[0].pvBuffer && OutBuf[0].cbBuffer)
        PipeWrite(Out, OutBuf[0].pvBuffer, OutBuf[0].cbBuffer);
    if (OutBuf[0].pvBuffer)
        FreeContextBuffer(OutBuf[0].pvBuffer);

    if (!First)
        PipeKeepExtra(In, &InBuf[1]);

    if (Status == SEC_E_OK)
    {
        ok(Attr & ISC_RET_CONFIDENTIALITY, "Missing ISC_RET_CONFIDENTIALITY in 0x%lx\n", Attr);
        ok(Attr & ISC_RET_STREAM, "Missing ISC_RET_STREAM in 0x%lx\n", Attr);
    }
    return Status;
}

static
SECURITY_STATUS
ServerStep(
    _In_ PCredHandle Cred,
    _Inout_ PCtxtHandle Ctx,
    _In_ BOOLEAN First,
    _Inout_ PTEST_PIPE In,
    _Inout_ PTEST_PIPE Out)
{
    SecBuffer InBuf[2], OutBuf[1];
    SecBufferDesc InDesc = { SECBUFFER_VERSION, 2, InBuf };
    SecBufferDesc OutDesc = { SECBUFFER_VERSION, 1, OutBuf };
    SECURITY_STATUS Status;
    ULONG Attr = 0;

    InBuf[0].BufferType = SECBUFFER_TOKEN;
    InBuf[0].pvBuffer = In->Data;
    InBuf[0].cbBuffer = In->Size;
    InBuf[1].BufferType = SECBUFFER_EMPTY;
    InBuf[1].pvBuffer = NULL;
    InBuf[1].cbBuffer = 0;
    OutBuf[0].BufferType = SECBUFFER_TOKEN;
    OutBuf[0].pvBuffer = NULL;
    OutBuf[0].cbBuffer = 0;

    Status = AcceptSecurityContext(Cred, First ? NULL : Ctx, &InDesc, SERVER_FLAGS, 0,
                                   Ctx, &OutDesc, &Attr, NULL);

    if (OutBuf[0].pvBuffer && OutBuf[0].cbBuffer)
        PipeWrite(Out, OutBuf[0].pvBuffer, OutBuf[0].cbBuffer);
    if (OutBuf[0].pvBuffer)
        FreeContextBuffer(OutBuf[0].pvBuffer);

    PipeKeepExtra(In, &InBuf[1]);

    if (Status == SEC_E_OK)
    {
        ok(Attr & ASC_RET_CONFIDENTIALITY, "Missing ASC_RET_CONFIDENTIALITY in 0x%lx\n", Attr);
        ok(Attr & ASC_RET_STREAM, "Missing ASC_RET_STREAM in 0x%lx\n", Attr);
        ok(Attr & ASC_RET_ALLOCATED_MEMORY, "Missing ASC_RET_ALLOCATED_MEMORY in 0x%lx\n", Attr);
    }
    return Status;
}

static
BOOLEAN
RunHandshake(
    _In_ PCredHandle ClientCred,
    _In_ PCredHandle ServerCred,
    _Out_ PCtxtHandle Client,
    _Out_ PCtxtHandle Server)
{
    static TEST_PIPE ToServer, ToClient;
    SECURITY_STATUS ClientStatus, ServerStatus = SEC_I_CONTINUE_NEEDED;
    BOOLEAN ServerStarted = FALSE;
    ULONG Round;

    ToServer.Size = 0;
    ToClient.Size = 0;

    ClientStatus = ClientStep(ClientCred, Client, TRUE, &ToClient, &ToServer);
    ok(ClientStatus == SEC_I_CONTINUE_NEEDED, "First ISC returned 0x%lx\n", ClientStatus);
    if (ClientStatus != SEC_I_CONTINUE_NEEDED)
        return FALSE;

    for (Round = 0; Round < 10; Round++)
    {
        if (ToServer.Size && ServerStatus != SEC_E_OK)
        {
            ServerStatus = ServerStep(ServerCred, Server, !ServerStarted, &ToServer, &ToClient);
            ServerStarted = TRUE;
            if (FAILED(ServerStatus))
            {
                ok(0, "ASC returned 0x%lx\n", ServerStatus);
                return FALSE;
            }
        }

        if (ToClient.Size && ClientStatus != SEC_E_OK)
        {
            ClientStatus = ClientStep(ClientCred, Client, FALSE, &ToClient, &ToServer);
            if (FAILED(ClientStatus))
            {
                ok(0, "ISC returned 0x%lx\n", ClientStatus);
                return FALSE;
            }
        }

        if (ClientStatus == SEC_E_OK && ServerStatus == SEC_E_OK)
            return TRUE;
    }

    ok(0, "Handshake did not finish (client 0x%lx, server 0x%lx)\n", ClientStatus, ServerStatus);
    return FALSE;
}

static
ULONG
SealData(
    _In_ PCtxtHandle Ctx,
    _In_ PSecPkgContext_StreamSizes Sizes,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size,
    _Out_writes_bytes_(Room) PBYTE Record,
    _In_ ULONG Room)
{
    SecBuffer Buf[4];
    SecBufferDesc Desc = { SECBUFFER_VERSION, 4, Buf };
    SECURITY_STATUS Status;

    if (Sizes->cbHeader + Size + Sizes->cbTrailer > Room)
        return 0;

    CopyMemory(Record + Sizes->cbHeader, Data, Size);
    Buf[0].BufferType = SECBUFFER_STREAM_HEADER;
    Buf[0].pvBuffer = Record;
    Buf[0].cbBuffer = Sizes->cbHeader;
    Buf[1].BufferType = SECBUFFER_DATA;
    Buf[1].pvBuffer = Record + Sizes->cbHeader;
    Buf[1].cbBuffer = Size;
    Buf[2].BufferType = SECBUFFER_STREAM_TRAILER;
    Buf[2].pvBuffer = Record + Sizes->cbHeader + Size;
    Buf[2].cbBuffer = Sizes->cbTrailer;
    Buf[3].BufferType = SECBUFFER_EMPTY;
    Buf[3].pvBuffer = NULL;
    Buf[3].cbBuffer = 0;

    Status = EncryptMessage(Ctx, 0, &Desc, 0);
    ok(Status == SEC_E_OK, "EncryptMessage returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
        return 0;

    ok(Buf[0].cbBuffer == Sizes->cbHeader, "Header size %lu, expected %lu\n", Buf[0].cbBuffer, Sizes->cbHeader);
    ok(Buf[1].cbBuffer == Size, "Data size %lu, expected %lu\n", Buf[1].cbBuffer, Size);
    return Buf[0].cbBuffer + Buf[1].cbBuffer + Buf[2].cbBuffer;
}

static
SECURITY_STATUS
OpenData(
    _In_ PCtxtHandle Ctx,
    _Inout_updates_bytes_(Size) PBYTE Record,
    _In_ ULONG Size,
    _Out_ SecBuffer Buf[4])
{
    SecBufferDesc Desc = { SECBUFFER_VERSION, 4, Buf };
    ULONG i;

    Buf[0].BufferType = SECBUFFER_DATA;
    Buf[0].pvBuffer = Record;
    Buf[0].cbBuffer = Size;
    for (i = 1; i < 4; i++)
    {
        Buf[i].BufferType = SECBUFFER_EMPTY;
        Buf[i].pvBuffer = NULL;
        Buf[i].cbBuffer = 0;
    }

    return DecryptMessage(Ctx, &Desc, 0, NULL);
}

static
VOID
CheckTransfer(
    _In_ PCtxtHandle From,
    _In_ PCtxtHandle To,
    _In_ PSecPkgContext_StreamSizes Sizes,
    _In_z_ PCSTR Message)
{
    static BYTE Record[0x9000];
    SecBuffer Buf[4];
    SECURITY_STATUS Status;
    ULONG Size, Length = (ULONG)strlen(Message);

    Size = SealData(From, Sizes, Message, Length, Record, sizeof(Record));
    if (!Size)
        return;

    /* A partial record asks for the rest */
    Status = OpenData(To, Record, 3, Buf);
    ok(Status == SEC_E_INCOMPLETE_MESSAGE, "Short DecryptMessage returned 0x%lx\n", Status);
    ok(Buf[0].BufferType == SECBUFFER_MISSING, "Buffer 0 type %lu\n", Buf[0].BufferType);
    ok(Buf[1].BufferType == SECBUFFER_MISSING, "Buffer 1 type %lu\n", Buf[1].BufferType);

    Status = OpenData(To, Record, Size - 1, Buf);
    ok(Status == SEC_E_INCOMPLETE_MESSAGE, "Truncated DecryptMessage returned 0x%lx\n", Status);
    ok(Buf[1].BufferType == SECBUFFER_MISSING && Buf[1].cbBuffer == 1,
       "Missing buffer type %lu size %lu\n", Buf[1].BufferType, Buf[1].cbBuffer);

    Status = OpenData(To, Record, Size, Buf);
    ok(Status == SEC_E_OK, "DecryptMessage returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
        return;

    ok(Buf[0].BufferType == SECBUFFER_STREAM_HEADER, "Buffer 0 type %lu\n", Buf[0].BufferType);
    ok(Buf[1].BufferType == SECBUFFER_DATA, "Buffer 1 type %lu\n", Buf[1].BufferType);
    ok(Buf[2].BufferType == SECBUFFER_STREAM_TRAILER, "Buffer 2 type %lu\n", Buf[2].BufferType);
    ok(Buf[3].BufferType == SECBUFFER_EMPTY, "Buffer 3 type %lu\n", Buf[3].BufferType);
    ok(Buf[1].cbBuffer == Length, "Plaintext size %lu, expected %lu\n", Buf[1].cbBuffer, Length);
    if (Buf[1].cbBuffer == Length)
        ok(!memcmp(Buf[1].pvBuffer, Message, Length), "Plaintext mismatch\n");
}

static
VOID
CheckExtra(
    _In_ PCtxtHandle From,
    _In_ PCtxtHandle To,
    _In_ PSecPkgContext_StreamSizes Sizes)
{
    static BYTE Records[0x4000];
    SecBuffer Buf[4];
    SECURITY_STATUS Status;
    ULONG First, Second;

    First = SealData(From, Sizes, "first", 5, Records, sizeof(Records));
    if (!First)
        return;
    Second = SealData(From, Sizes, "second", 6, Records + First, sizeof(Records) - First);
    if (!Second)
        return;

    Status = OpenData(To, Records, First + Second, Buf);
    ok(Status == SEC_E_OK, "DecryptMessage returned 0x%lx\n", Status);
    ok(Buf[3].BufferType == SECBUFFER_EXTRA, "Buffer 3 type %lu\n", Buf[3].BufferType);
    ok(Buf[3].cbBuffer == Second, "Extra size %lu, expected %lu\n", Buf[3].cbBuffer, Second);
    ok(Buf[3].pvBuffer == Records + First, "Extra points at %p, expected %p\n", Buf[3].pvBuffer, Records + First);
    if (Buf[3].BufferType != SECBUFFER_EXTRA)
        return;

    Status = OpenData(To, Records + First, Second, Buf);
    ok(Status == SEC_E_OK, "Second DecryptMessage returned 0x%lx\n", Status);
    ok(Buf[1].cbBuffer == 6 && !memcmp(Buf[1].pvBuffer, "second", 6), "Second record mismatch\n");
}

static
VOID
CheckAttributes(
    _In_ PCtxtHandle Client,
    _In_ PCtxtHandle Server,
    _In_ PCCERT_CONTEXT Cert,
    _Out_ PSecPkgContext_StreamSizes ClientSizes,
    _Out_ PSecPkgContext_StreamSizes ServerSizes)
{
    SecPkgContext_ConnectionInfo Info;
    SecPkgContext_Bindings ClientBind, ServerBind;
    PCCERT_CONTEXT Remote = NULL;
    SECURITY_STATUS Status;

    Status = QueryContextAttributesW(Client, SECPKG_ATTR_STREAM_SIZES, ClientSizes);
    ok(Status == SEC_E_OK, "Client STREAM_SIZES returned 0x%lx\n", Status);
    Status = QueryContextAttributesW(Server, SECPKG_ATTR_STREAM_SIZES, ServerSizes);
    ok(Status == SEC_E_OK, "Server STREAM_SIZES returned 0x%lx\n", Status);
    ok(ClientSizes->cbMaximumMessage == 16384, "cbMaximumMessage %lu\n", ClientSizes->cbMaximumMessage);
    ok(ClientSizes->cbBuffers == 4, "cbBuffers %lu\n", ClientSizes->cbBuffers);
    ok(ClientSizes->cbHeader == ServerSizes->cbHeader, "Header sizes differ\n");
    ok(ClientSizes->cbTrailer == ServerSizes->cbTrailer, "Trailer sizes differ\n");

    Status = QueryContextAttributesW(Client, SECPKG_ATTR_CONNECTION_INFO, &Info);
    ok(Status == SEC_E_OK, "Client CONNECTION_INFO returned 0x%lx\n", Status);
    ok(Info.dwProtocol == SP_PROT_TLS1_2_CLIENT, "Client protocol 0x%lx\n", Info.dwProtocol);
    Status = QueryContextAttributesW(Server, SECPKG_ATTR_CONNECTION_INFO, &Info);
    ok(Status == SEC_E_OK, "Server CONNECTION_INFO returned 0x%lx\n", Status);
    ok(Info.dwProtocol == SP_PROT_TLS1_2_SERVER, "Server protocol 0x%lx\n", Info.dwProtocol);

    Status = QueryContextAttributesW(Client, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &Remote);
    ok(Status == SEC_E_OK, "Client REMOTE_CERT_CONTEXT returned 0x%lx\n", Status);
    if (Status == SEC_E_OK && Remote)
    {
        ok(Remote->cbCertEncoded == Cert->cbCertEncoded &&
           !memcmp(Remote->pbCertEncoded, Cert->pbCertEncoded, Cert->cbCertEncoded),
           "Remote certificate differs from the server certificate\n");
        CertFreeCertificateContext(Remote);
    }

    Remote = NULL;
    Status = QueryContextAttributesW(Server, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &Remote);
    ok(Status == SEC_E_NO_CREDENTIALS, "Server REMOTE_CERT_CONTEXT returned 0x%lx\n", Status);

    Status = QueryContextAttributesW(Client, SECPKG_ATTR_ENDPOINT_BINDINGS, &ClientBind);
    ok(Status == SEC_E_OK, "Client ENDPOINT_BINDINGS returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
        return;
    Status = QueryContextAttributesW(Server, SECPKG_ATTR_ENDPOINT_BINDINGS, &ServerBind);
    ok(Status == SEC_E_OK, "Server ENDPOINT_BINDINGS returned 0x%lx\n", Status);
    if (Status == SEC_E_OK)
    {
        ok(ClientBind.BindingsLength == ServerBind.BindingsLength &&
           !memcmp(ClientBind.Bindings, ServerBind.Bindings, ClientBind.BindingsLength),
           "Endpoint bindings differ\n");
        ok(ServerBind.Bindings->dwApplicationDataOffset == sizeof(SEC_CHANNEL_BINDINGS),
           "Application data offset %lu\n", ServerBind.Bindings->dwApplicationDataOffset);
        FreeContextBuffer(ServerBind.Bindings);
    }
    FreeContextBuffer(ClientBind.Bindings);
}

static
VOID
CheckShutdown(
    _In_ PCredHandle ClientCred,
    _In_ PCtxtHandle Client,
    _In_ PCtxtHandle Server)
{
    static TEST_PIPE Empty, Notify;
    SecBuffer Token, Buf[4];
    SecBufferDesc Desc = { SECBUFFER_VERSION, 1, &Token };
    DWORD Kind = SCHANNEL_SHUTDOWN;
    SECURITY_STATUS Status;

    Token.BufferType = SECBUFFER_TOKEN;
    Token.pvBuffer = &Kind;
    Token.cbBuffer = sizeof(Kind);
    Status = ApplyControlToken(Client, &Desc);
    ok(Status == SEC_E_OK, "ApplyControlToken returned 0x%lx\n", Status);

    Empty.Size = 0;
    Notify.Size = 0;
    Status = ClientStep(ClientCred, Client, FALSE, &Empty, &Notify);
    ok(Status == SEC_E_OK, "Shutdown ISC returned 0x%lx\n", Status);
    ok(Notify.Size != 0, "No close_notify produced\n");
    if (!Notify.Size)
        return;

    Status = OpenData(Server, Notify.Data, Notify.Size, Buf);
    ok(Status == SEC_I_CONTEXT_EXPIRED, "close_notify DecryptMessage returned 0x%lx\n", Status);
}

START_TEST(Loopback)
{
    CredHandle ClientCred, ServerCred;
    CtxtHandle Client, Server;
    SecPkgContext_StreamSizes ClientSizes = { 0 }, ServerSizes = { 0 };
    PCCERT_CONTEXT Cert;
    HCRYPTPROV Prov;
    SECURITY_STATUS Status;

    Cert = CreateTestCertificate(&Prov);
    if (!Cert)
    {
        DeleteTestCertificate(NULL, Prov);
        return;
    }

    Status = AcquireTestCredentials(Cert, TRUE, &ServerCred);
    ok(Status == SEC_E_OK, "Server AcquireCredentialsHandle returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
    {
        DeleteTestCertificate(Cert, Prov);
        return;
    }

    Status = AcquireTestCredentials(NULL, FALSE, &ClientCred);
    ok(Status == SEC_E_OK, "Client AcquireCredentialsHandle returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
    {
        FreeCredentialsHandle(&ServerCred);
        DeleteTestCertificate(Cert, Prov);
        return;
    }

    if (RunHandshake(&ClientCred, &ServerCred, &Client, &Server))
    {
        CheckAttributes(&Client, &Server, Cert, &ClientSizes, &ServerSizes);
        CheckTransfer(&Client, &Server, &ClientSizes, "client to server");
        CheckTransfer(&Server, &Client, &ServerSizes, "server to client");
        CheckExtra(&Client, &Server, &ClientSizes);
        CheckShutdown(&ClientCred, &Client, &Server);

        DeleteSecurityContext(&Client);
        DeleteSecurityContext(&Server);
    }

    FreeCredentialsHandle(&ClientCred);
    FreeCredentialsHandle(&ServerCred);
    DeleteTestCertificate(Cert, Prov);
}
