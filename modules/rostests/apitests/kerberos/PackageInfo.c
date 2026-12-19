/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kerberos SSPI package information
 */

#include <apitest.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <ntsecapi.h>

#define KERBEROS_CAPS       0x028F3BBF
#define KERBEROS_RPCID      16
#define KERBEROS_MAX_TOKEN  48000

static
VOID
CheckInfo(
    _In_ PSecPkgInfoW Info)
{
    ok(Info->fCapabilities == KERBEROS_CAPS, "fCapabilities 0x%lx\n", Info->fCapabilities);
    ok(Info->wVersion == 1, "wVersion %u\n", Info->wVersion);
    ok(Info->wRPCID == KERBEROS_RPCID, "wRPCID %u\n", Info->wRPCID);
    ok(Info->cbMaxToken == KERBEROS_MAX_TOKEN, "cbMaxToken %lu\n", Info->cbMaxToken);
    ok(Info->Name != NULL && wcscmp(Info->Name, MICROSOFT_KERBEROS_NAME_W) == 0,
       "Name %S\n", Info->Name ? Info->Name : L"(null)");
    ok(Info->Comment != NULL && Info->Comment[0] != 0, "Comment missing\n");
}


static
VOID
TestQueryPackage(VOID)
{
    PSecPkgInfoW Info = NULL;
    SECURITY_STATUS Status;

    Status = QuerySecurityPackageInfoW(MICROSOFT_KERBEROS_NAME_W, &Info);
    ok(Status == SEC_E_OK, "QuerySecurityPackageInfoW returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
        return;

    CheckInfo(Info);
    FreeContextBuffer(Info);
}


static
VOID
TestEnumerate(VOID)
{
    PSecPkgInfoW Packages = NULL;
    ULONG Count = 0;
    ULONG Index;
    BOOLEAN Found = FALSE;
    SECURITY_STATUS Status;

    Status = EnumerateSecurityPackagesW(&Count, &Packages);
    ok(Status == SEC_E_OK, "EnumerateSecurityPackagesW returned 0x%lx\n", Status);
    if (Status != SEC_E_OK)
        return;

    for (Index = 0; Index < Count; Index++)
    {
        if (Packages[Index].Name != NULL && wcscmp(Packages[Index].Name, MICROSOFT_KERBEROS_NAME_W) == 0)
        {
            Found = TRUE;
            CheckInfo(&Packages[Index]);
        }
    }

    ok(Found, "Kerberos is not in the package list\n");
    FreeContextBuffer(Packages);
}


static
VOID
TestCredentials(VOID)
{
    CredHandle Credential;
    TimeStamp Expiry;
    SECURITY_STATUS Status;

    Status = AcquireCredentialsHandleW(NULL,
                                       MICROSOFT_KERBEROS_NAME_W,
                                       SECPKG_CRED_OUTBOUND,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &Credential,
                                       &Expiry);
    ok(Status == SEC_E_OK || Status == SEC_E_NO_CREDENTIALS,
       "AcquireCredentialsHandleW returned 0x%lx\n", Status);
    if (Status == SEC_E_OK)
        FreeCredentialsHandle(&Credential);

    Status = AcquireCredentialsHandleW(NULL,
                                       MICROSOFT_KERBEROS_NAME_W,
                                       0,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &Credential,
                                       &Expiry);
    ok(Status != SEC_E_OK, "AcquireCredentialsHandleW without a direction succeeded\n");
    if (Status == SEC_E_OK)
        FreeCredentialsHandle(&Credential);
}


START_TEST(PackageInfo)
{
    TestQueryPackage();
    TestEnumerate();
    TestCredentials();
}
