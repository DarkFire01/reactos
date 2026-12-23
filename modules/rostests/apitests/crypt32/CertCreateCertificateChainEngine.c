/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Certificate chain configuration versions and store selection
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>

static
VOID
CheckConfig(
    _In_ PCERT_CHAIN_ENGINE_CONFIG Config,
    _In_ BOOL Expected)
{
    HCERTCHAINENGINE Engine = (HCERTCHAINENGINE)(ULONG_PTR)0xdeadbeef;
    BOOL Result;
    DWORD Error;

    SetLastError(0xdeadbeef);
    Result = CertCreateCertificateChainEngine(Config, &Engine);
    Error = GetLastError();
    ok(Result == Expected, "Size %lu returned %d, error %#lx\n", Config->cbSize, Result, Error);
    if (Result)
    {
        ok(Engine != NULL, "Missing engine for size %lu\n", Config->cbSize);
        CertFreeCertificateChainEngine(Engine);
    }
    else
    {
        ok(Error == (DWORD)E_INVALIDARG, "Unexpected error %#lx\n", Error);
        ok(!Engine, "Engine was not cleared, got %p\n", Engine);
    }
}

START_TEST(CertCreateCertificateChainEngine)
{
    const DWORD BaseSize = FIELD_OFFSET(CERT_CHAIN_ENGINE_CONFIG, hExclusiveRoot);
    const DWORD Win7Size = FIELD_OFFSET(CERT_CHAIN_ENGINE_CONFIG, dwExclusiveFlags);
    CERT_CHAIN_ENGINE_CONFIG Config = {0};
    HCERTSTORE Store;

    ok(sizeof(Config) == (sizeof(void *) == 8 ? 88 : 52), "Size %u\n", (UINT)sizeof(Config));
    Config.cbSize = BaseSize - 1;
    CheckConfig(&Config, FALSE);
    Config.cbSize = BaseSize;
    CheckConfig(&Config, TRUE);
    Config.cbSize = Win7Size - 1;
    CheckConfig(&Config, FALSE);
    Config.cbSize = Win7Size;
    CheckConfig(&Config, TRUE);
    Config.cbSize = Win7Size + sizeof(DWORD);
    CheckConfig(&Config, TRUE);
    Config.cbSize = sizeof(Config);
    CheckConfig(&Config, TRUE);
    Config.cbSize = sizeof(Config) + 1;
    CheckConfig(&Config, FALSE);

    Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    ok(Store != NULL, "Failed to open store, error %lu\n", GetLastError());
    if (!Store)
        return;

    Config.cbSize = sizeof(Config);
    Config.hExclusiveRoot = Store;
    CheckConfig(&Config, TRUE);
    Config.hRestrictedOther = Store;
    CheckConfig(&Config, FALSE);
    Config.hExclusiveRoot = NULL;
    Config.hExclusiveTrustedPeople = Store;
    CheckConfig(&Config, FALSE);
    Config.cbSize = BaseSize;
    CheckConfig(&Config, TRUE);
    CertCloseStore(Store, 0);
}
