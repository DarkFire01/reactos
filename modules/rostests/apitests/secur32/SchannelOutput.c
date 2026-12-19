/*
 * PROJECT: ReactOS API tests
 * LICENSE: GPL-2.0-or-later
 * PURPOSE: Schannel output selection for the initial client token
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>

START_TEST(SchannelOutput)
{
    static const struct
    {
        ULONG Count;
        ULONG First;
        ULONG Second;
        ULONG Token;
    } Cases[] =
    {
        { 1, SECBUFFER_EMPTY, SECBUFFER_EMPTY, 0 },
        { 1, SECBUFFER_TOKEN, SECBUFFER_EMPTY, 0 },
        { 2, SECBUFFER_EMPTY, SECBUFFER_TOKEN, 1 },
        { 2, SECBUFFER_ALERT, SECBUFFER_EMPTY, 1 },
        { 2, SECBUFFER_EMPTY, SECBUFFER_EMPTY, 0 }
    };
    SCHANNEL_CRED Options = {0};
    CredHandle Cred;
    CtxtHandle Context;
    SecBuffer Buffers[2];
    SecBufferDesc Output = { SECBUFFER_VERSION, 0, Buffers };
    SECURITY_STATUS Status;
    TimeStamp Expiry;
    ULONG Flags, Attributes, i, j;
    BYTE Storage[4096];

    Options.dwVersion = SCHANNEL_CRED_VERSION;
    Options.dwFlags = SCH_CRED_NO_DEFAULT_CREDS;
    Status = AcquireCredentialsHandleW(NULL, (PWSTR)UNISP_NAME_W, SECPKG_CRED_OUTBOUND,
                                       NULL, &Options, NULL, NULL, &Cred, &Expiry);
    ok_hex(Status, SEC_E_OK);
    if (Status != SEC_E_OK)
        return;

    Flags = ISC_REQ_STREAM | ISC_REQ_CONFIDENTIALITY;
    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        ZeroMemory(Buffers, sizeof(Buffers));
        Buffers[0].BufferType = Cases[i].First;
        Buffers[1].BufferType = Cases[i].Second;
        Output.cBuffers = Cases[i].Count;
        Status = InitializeSecurityContextW(&Cred, NULL, L"localhost", Flags | ISC_REQ_ALLOCATE_MEMORY,
                                             0, SECURITY_NATIVE_DREP, NULL, 0, &Context, &Output,
                                             &Attributes, &Expiry);
        ok_hex(Status, SEC_I_CONTINUE_NEEDED);
        if (Status != SEC_I_CONTINUE_NEEDED)
            continue;

        for (j = 0; j < Output.cBuffers; j++)
        {
            if (j == Cases[i].Token)
            {
                ok_hex(Buffers[j].BufferType, SECBUFFER_TOKEN);
                ok(Buffers[j].pvBuffer && Buffers[j].cbBuffer, "Case %lu has no token\n", i);
            }
            else
            {
                ok_hex(Buffers[j].BufferType, j ? Cases[i].Second : Cases[i].First);
                ok(Buffers[j].pvBuffer == NULL, "Case %lu used the wrong slot\n", i);
            }
            if (Buffers[j].pvBuffer)
                FreeContextBuffer(Buffers[j].pvBuffer);
        }
        DeleteSecurityContext(&Context);
    }

    Output.cBuffers = 1;
    Buffers[0].BufferType = SECBUFFER_EMPTY;
    Buffers[0].pvBuffer = Storage;
    Buffers[0].cbBuffer = sizeof(Storage);
    Status = InitializeSecurityContextW(&Cred, NULL, L"localhost", Flags,
                                         0, SECURITY_NATIVE_DREP, NULL, 0, &Context, &Output,
                                         &Attributes, &Expiry);
    ok_hex(Status, SEC_E_INVALID_TOKEN);
    if (Status == SEC_I_CONTINUE_NEEDED)
        DeleteSecurityContext(&Context);
    FreeCredentialsHandle(&Cred);
}
