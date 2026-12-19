/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     In process NTLM and Negotiate exchanges through SSPI
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#define SECURITY_WIN32
#include <security.h>
#include <lm.h>

#define TEST_USER L"rostest_sspi"
#define TEST_PASSWORD L"R0sTest!Sspi42"

typedef struct _EXCHANGE
{
    CredHandle ClientCred;
    CredHandle ServerCred;
    CtxtHandle ClientCtx;
    CtxtHandle ServerCtx;
    BOOL HaveClientCtx;
    BOOL HaveServerCtx;
    ULONG MaxToken;
} EXCHANGE, *PEXCHANGE;

static
BOOL
CreateTestUser(VOID)
{
    USER_INFO_1 Info;

    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = TEST_USER;
    Info.usri1_password = TEST_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;

    NetUserDel(NULL, TEST_USER);
    return NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL) == NERR_Success;
}

static
VOID
CloseExchange(
    _Inout_ PEXCHANGE Exchange)
{
    if (Exchange->HaveClientCtx)
        DeleteSecurityContext(&Exchange->ClientCtx);
    if (Exchange->HaveServerCtx)
        DeleteSecurityContext(&Exchange->ServerCtx);

    FreeCredentialsHandle(&Exchange->ClientCred);
    FreeCredentialsHandle(&Exchange->ServerCred);
}

/* Runs the token loop until both sides finish, returns the last failing status or SEC_E_OK */
static
SECURITY_STATUS
RunExchange(
    _In_ PCWSTR Package,
    _In_ PCWSTR Password,
    _Out_ PEXCHANGE Exchange)
{
    SEC_WINNT_AUTH_IDENTITY_W Identity;
    PSecPkgInfoW Info;
    SecBufferDesc InDesc, OutDesc;
    SecBuffer InBuf, OutBuf;
    PUCHAR ClientToken = NULL;
    PUCHAR ServerToken = NULL;
    ULONG ClientLength = 0;
    ULONG ServerLength = 0;
    ULONG Attributes;
    TimeStamp Expiry;
    SECURITY_STATUS ClientStatus = SEC_I_CONTINUE_NEEDED;
    SECURITY_STATUS ServerStatus = SEC_I_CONTINUE_NEEDED;
    SECURITY_STATUS Status;
    ULONG Round;

    ZeroMemory(Exchange, sizeof(*Exchange));

    Status = QuerySecurityPackageInfoW((SEC_WCHAR *)Package, &Info);
    if (Status != SEC_E_OK)
        return Status;
    Exchange->MaxToken = Info->cbMaxToken;
    FreeContextBuffer(Info);

    ZeroMemory(&Identity, sizeof(Identity));
    Identity.User = (USHORT *)TEST_USER;
    Identity.UserLength = (ULONG)wcslen(TEST_USER);
    Identity.Domain = NULL;
    Identity.DomainLength = 0;
    Identity.Password = (USHORT *)Password;
    Identity.PasswordLength = (ULONG)wcslen(Password);
    Identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;

    Status = AcquireCredentialsHandleW(NULL, (SEC_WCHAR *)Package, SECPKG_CRED_OUTBOUND, NULL,
                                       &Identity, NULL, NULL, &Exchange->ClientCred, &Expiry);
    if (Status != SEC_E_OK)
        return Status;

    Status = AcquireCredentialsHandleW(NULL, (SEC_WCHAR *)Package, SECPKG_CRED_INBOUND, NULL,
                                       NULL, NULL, NULL, &Exchange->ServerCred, &Expiry);
    if (Status != SEC_E_OK)
    {
        FreeCredentialsHandle(&Exchange->ClientCred);
        return Status;
    }

    ClientToken = HeapAlloc(GetProcessHeap(), 0, Exchange->MaxToken);
    ServerToken = HeapAlloc(GetProcessHeap(), 0, Exchange->MaxToken);
    if (ClientToken == NULL || ServerToken == NULL)
    {
        Status = SEC_E_INSUFFICIENT_MEMORY;
        goto Quit;
    }

    for (Round = 0; Round < 6; Round++)
    {
        if (ClientStatus == SEC_I_CONTINUE_NEEDED)
        {
            InBuf.BufferType = SECBUFFER_TOKEN;
            InBuf.cbBuffer = ServerLength;
            InBuf.pvBuffer = ServerToken;
            InDesc.ulVersion = SECBUFFER_VERSION;
            InDesc.cBuffers = 1;
            InDesc.pBuffers = &InBuf;

            OutBuf.BufferType = SECBUFFER_TOKEN;
            OutBuf.cbBuffer = Exchange->MaxToken;
            OutBuf.pvBuffer = ClientToken;
            OutDesc.ulVersion = SECBUFFER_VERSION;
            OutDesc.cBuffers = 1;
            OutDesc.pBuffers = &OutBuf;

            ClientStatus = InitializeSecurityContextW(&Exchange->ClientCred,
                                                      Exchange->HaveClientCtx ? &Exchange->ClientCtx : NULL,
                                                      L"localhost",
                                                      ISC_REQ_CONFIDENTIALITY | ISC_REQ_INTEGRITY,
                                                      0,
                                                      SECURITY_NATIVE_DREP,
                                                      Exchange->HaveClientCtx ? &InDesc : NULL,
                                                      0,
                                                      &Exchange->ClientCtx,
                                                      &OutDesc,
                                                      &Attributes,
                                                      &Expiry);
            if (FAILED(ClientStatus))
            {
                Status = ClientStatus;
                goto Quit;
            }
            Exchange->HaveClientCtx = TRUE;
            ClientLength = OutBuf.cbBuffer;
        }

        if (ClientLength == 0 && ServerStatus == SEC_E_OK)
            break;

        if (ServerStatus == SEC_I_CONTINUE_NEEDED && ClientLength != 0)
        {
            InBuf.BufferType = SECBUFFER_TOKEN;
            InBuf.cbBuffer = ClientLength;
            InBuf.pvBuffer = ClientToken;
            InDesc.ulVersion = SECBUFFER_VERSION;
            InDesc.cBuffers = 1;
            InDesc.pBuffers = &InBuf;

            OutBuf.BufferType = SECBUFFER_TOKEN;
            OutBuf.cbBuffer = Exchange->MaxToken;
            OutBuf.pvBuffer = ServerToken;
            OutDesc.ulVersion = SECBUFFER_VERSION;
            OutDesc.cBuffers = 1;
            OutDesc.pBuffers = &OutBuf;

            ServerStatus = AcceptSecurityContext(&Exchange->ServerCred,
                                                 Exchange->HaveServerCtx ? &Exchange->ServerCtx : NULL,
                                                 &InDesc,
                                                 ASC_REQ_CONFIDENTIALITY | ASC_REQ_INTEGRITY,
                                                 SECURITY_NATIVE_DREP,
                                                 &Exchange->ServerCtx,
                                                 &OutDesc,
                                                 &Attributes,
                                                 &Expiry);
            if (FAILED(ServerStatus))
            {
                Status = ServerStatus;
                goto Quit;
            }
            Exchange->HaveServerCtx = TRUE;
            ServerLength = OutBuf.cbBuffer;
            ClientLength = 0;
        }

        if (ClientStatus == SEC_E_OK && ServerStatus == SEC_E_OK)
            break;
    }

    Status = (ClientStatus == SEC_E_OK && ServerStatus == SEC_E_OK) ? SEC_E_OK : SEC_E_INTERNAL_ERROR;

Quit:
    HeapFree(GetProcessHeap(), 0, ClientToken);
    HeapFree(GetProcessHeap(), 0, ServerToken);
    if (Status != SEC_E_OK)
        CloseExchange(Exchange);
    return Status;
}

static
VOID
TestMessages(
    _In_ PCWSTR Package,
    _Inout_ PEXCHANGE Exchange)
{
    static const char Message[] = "ReactOS SSPI round trip";
    SecPkgContext_Sizes Sizes;
    SecBufferDesc Desc;
    SecBuffer Buffers[2];
    UCHAR Trailer[256];
    UCHAR Data[sizeof(Message)];
    ULONG Qop;
    SECURITY_STATUS Status;

    Status = QueryContextAttributesW(&Exchange->ClientCtx, SECPKG_ATTR_SIZES, &Sizes);
    ok(Status == SEC_E_OK, "%S: sizes failed 0x%08lx\n", Package, Status);
    if (Status != SEC_E_OK || Sizes.cbSecurityTrailer > sizeof(Trailer) || Sizes.cbMaxSignature > sizeof(Trailer))
        return;

    /* Seal on the client, unseal on the server */
    memcpy(Data, Message, sizeof(Message));
    Buffers[0].BufferType = SECBUFFER_TOKEN;
    Buffers[0].cbBuffer = Sizes.cbSecurityTrailer;
    Buffers[0].pvBuffer = Trailer;
    Buffers[1].BufferType = SECBUFFER_DATA;
    Buffers[1].cbBuffer = sizeof(Data);
    Buffers[1].pvBuffer = Data;
    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = 2;
    Desc.pBuffers = Buffers;

    Status = EncryptMessage(&Exchange->ClientCtx, 0, &Desc, 0);
    ok(Status == SEC_E_OK, "%S: EncryptMessage failed 0x%08lx\n", Package, Status);
    ok(memcmp(Data, Message, sizeof(Message)) != 0, "%S: data was not sealed\n", Package);

    Status = DecryptMessage(&Exchange->ServerCtx, &Desc, 0, &Qop);
    ok(Status == SEC_E_OK, "%S: DecryptMessage failed 0x%08lx\n", Package, Status);
    ok(memcmp(Buffers[1].pvBuffer, Message, sizeof(Message)) == 0, "%S: round trip mismatch\n", Package);

    /* A second message keeps the sequence numbers in step */
    memcpy(Data, Message, sizeof(Message));
    Buffers[0].cbBuffer = Sizes.cbSecurityTrailer;
    Buffers[1].cbBuffer = sizeof(Data);
    Buffers[1].pvBuffer = Data;
    Status = EncryptMessage(&Exchange->ServerCtx, 0, &Desc, 0);
    ok(Status == SEC_E_OK, "%S: server EncryptMessage failed 0x%08lx\n", Package, Status);
    Status = DecryptMessage(&Exchange->ClientCtx, &Desc, 0, &Qop);
    ok(Status == SEC_E_OK, "%S: client DecryptMessage failed 0x%08lx\n", Package, Status);
    ok(memcmp(Buffers[1].pvBuffer, Message, sizeof(Message)) == 0, "%S: reply mismatch\n", Package);

    /* Signatures, then a tampered one */
    memcpy(Data, Message, sizeof(Message));
    Buffers[0].cbBuffer = Sizes.cbMaxSignature;
    Buffers[1].cbBuffer = sizeof(Data);
    Buffers[1].pvBuffer = Data;
    Status = MakeSignature(&Exchange->ClientCtx, 0, &Desc, 0);
    ok(Status == SEC_E_OK, "%S: MakeSignature failed 0x%08lx\n", Package, Status);
    Status = VerifySignature(&Exchange->ServerCtx, &Desc, 0, &Qop);
    ok(Status == SEC_E_OK, "%S: VerifySignature failed 0x%08lx\n", Package, Status);

    Status = MakeSignature(&Exchange->ClientCtx, 0, &Desc, 0);
    ok(Status == SEC_E_OK, "%S: MakeSignature failed 0x%08lx\n", Package, Status);
    Data[0] ^= 1;
    Status = VerifySignature(&Exchange->ServerCtx, &Desc, 0, &Qop);
    ok(Status == SEC_E_MESSAGE_ALTERED, "%S: tampered signature gave 0x%08lx\n", Package, Status);
}

static
VOID
TestServerContext(
    _In_ PCWSTR Package,
    _Inout_ PEXCHANGE Exchange)
{
    SecPkgContext_NamesW Names;
    WCHAR User[UNLEN + 1];
    DWORD Length = ARRAYSIZE(User);
    SECURITY_STATUS Status;

    Status = QueryContextAttributesW(&Exchange->ServerCtx, SECPKG_ATTR_NAMES, &Names);
    ok(Status == SEC_E_OK, "%S: names failed 0x%08lx\n", Package, Status);
    if (Status == SEC_E_OK)
    {
        ok(wcsstr(Names.sUserName, TEST_USER) != NULL, "%S: unexpected user %S\n", Package, Names.sUserName);
        FreeContextBuffer(Names.sUserName);
    }

    Status = ImpersonateSecurityContext(&Exchange->ServerCtx);
    ok(Status == SEC_E_OK, "%S: ImpersonateSecurityContext failed 0x%08lx\n", Package, Status);
    if (Status == SEC_E_OK)
    {
        ok(GetUserNameW(User, &Length), "%S: GetUserNameW failed %lu\n", Package, GetLastError());
        ok(_wcsicmp(User, TEST_USER) == 0, "%S: impersonating %S\n", Package, User);
        Status = RevertSecurityContext(&Exchange->ServerCtx);
        ok(Status == SEC_E_OK, "%S: RevertSecurityContext failed 0x%08lx\n", Package, Status);
    }
}

static
VOID
TestPackage(
    _In_ PCWSTR Package)
{
    EXCHANGE Exchange;
    SECURITY_STATUS Status;

    Status = RunExchange(Package, TEST_PASSWORD, &Exchange);
    ok(Status == SEC_E_OK, "%S: exchange failed 0x%08lx\n", Package, Status);
    if (Status == SEC_E_OK)
    {
        TestMessages(Package, &Exchange);
        TestServerContext(Package, &Exchange);
        CloseExchange(&Exchange);
    }

    Status = RunExchange(Package, L"wrong password", &Exchange);
    ok(Status == SEC_E_LOGON_DENIED, "%S: wrong password gave 0x%08lx\n", Package, Status);
}

static
VOID
TestPackageInfo(VOID)
{
    PSecPkgInfoW Info;
    SECURITY_STATUS Status;

    Status = QuerySecurityPackageInfoW(L"CREDSSP", &Info);
    ok(Status == SEC_E_OK, "CREDSSP info failed 0x%08lx\n", Status);
    if (Status == SEC_E_OK)
    {
        ok(Info->fCapabilities == 0x810733, "CREDSSP caps 0x%lx\n", Info->fCapabilities);
        ok(Info->wVersion == 1, "CREDSSP version %u\n", Info->wVersion);
        ok(Info->wRPCID == 0xFFFF, "CREDSSP RPCID %u\n", Info->wRPCID);
        FreeContextBuffer(Info);
    }

    Status = QuerySecurityPackageInfoW(L"TSSSP", &Info);
    ok(Status == SEC_E_OK, "TSSSP info failed 0x%08lx\n", Status);
    if (Status == SEC_E_OK)
    {
        ok(Info->fCapabilities == 0x810230, "TSSSP caps 0x%lx\n", Info->fCapabilities);
        ok(Info->wRPCID == 22, "TSSSP RPCID %u\n", Info->wRPCID);
        ok(Info->cbMaxToken == 13000, "TSSSP max token %lu\n", Info->cbMaxToken);
        FreeContextBuffer(Info);
    }
}

START_TEST(Exchange)
{
    TestPackageInfo();

    if (!CreateTestUser())
    {
        skip("Cannot create the test user\n");
        return;
    }

    TestPackage(L"NTLM");
    TestPackage(L"Negotiate");

    NetUserDel(NULL, TEST_USER);
}
