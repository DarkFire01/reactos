/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Credential handles
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

#define SCHAN_MAX_CREDS 100

/* Protocols this package can negotiate */
#define SCHAN_SUPPORTED_CLIENT (SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_3_CLIENT)
#define SCHAN_SUPPORTED_SERVER (SP_PROT_TLS1_2_SERVER | SP_PROT_TLS1_3_SERVER)

static const WCHAR SchanProtocolsKey[] =
    L"SYSTEM\\CurrentControlSet\\Control\\SecurityProviders\\SCHANNEL\\Protocols";

static const struct
{
    PCWSTR Name;
    DWORD Client;
    DWORD Server;
} SchanProtocolNames[] =
{
    { L"TLS 1.0", SP_PROT_TLS1_0_CLIENT, SP_PROT_TLS1_0_SERVER },
    { L"TLS 1.1", SP_PROT_TLS1_1_CLIENT, SP_PROT_TLS1_1_SERVER },
    { L"TLS 1.2", SP_PROT_TLS1_2_CLIENT, SP_PROT_TLS1_2_SERVER },
    { L"TLS 1.3", SP_PROT_TLS1_3_CLIENT, SP_PROT_TLS1_3_SERVER },
};

static const ALG_ID SchanSupportedAlgs[] =
{
    CALG_AES_128,
    CALG_AES_256,
    CALG_SHA1,
    CALG_SHA_256,
    CALG_SHA_384,
    CALG_RSA_KEYX,
    CALG_RSA_SIGN,
    CALG_ECDH_EPHEM,
    CALG_ECDSA,
};

static
BOOLEAN
SchanReadDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    DWORD Type, Size = sizeof(*Value);

    return RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Value, &Size) == ERROR_SUCCESS &&
           Type == REG_DWORD;
}

/* Reads Enabled and DisabledByDefault for each protocol and side */
static
VOID
SchanReadProtocolConfig(
    _Out_ PDWORD Enabled,
    _Out_ PDWORD DisabledByDefault)
{
    HKEY Root, Key;
    WCHAR Path[64] = { 0 };
    DWORD Value;
    ULONG i, Side;

    *Enabled = 0;
    *DisabledByDefault = 0;
    for (i = 0; i < ARRAYSIZE(SchanProtocolNames); i++)
        *Enabled |= SchanProtocolNames[i].Client | SchanProtocolNames[i].Server;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SchanProtocolsKey, 0, KEY_READ, &Root) != ERROR_SUCCESS)
        return;

    for (i = 0; i < ARRAYSIZE(SchanProtocolNames); i++)
    {
        for (Side = 0; Side < 2; Side++)
        {
            DWORD Bit = Side ? SchanProtocolNames[i].Server : SchanProtocolNames[i].Client;

            _snwprintf(Path, ARRAYSIZE(Path) - 1, L"%s\\%s", SchanProtocolNames[i].Name, Side ? L"Server" : L"Client");
            if (RegOpenKeyExW(Root, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
                continue;

            if (SchanReadDword(Key, L"Enabled", &Value) && !Value)
                *Enabled &= ~Bit;
            if (SchanReadDword(Key, L"DisabledByDefault", &Value) && Value)
                *DisabledByDefault |= Bit;
            RegCloseKey(Key);
        }
    }
    RegCloseKey(Root);
}

DWORD
SchanDefaultProtocols(
    _In_ BOOLEAN Server)
{
    DWORD Enabled, DisabledByDefault;

    SchanReadProtocolConfig(&Enabled, &DisabledByDefault);
    Enabled &= ~DisabledByDefault;
    return Enabled & (Server ? SCHAN_SUPPORTED_SERVER : SCHAN_SUPPORTED_CLIENT);
}

static
DWORD
SchanResolveProtocols(
    _In_ BOOLEAN Server,
    _In_ DWORD Requested,
    _In_ DWORD Disabled)
{
    DWORD Enabled, DisabledByDefault;
    DWORD SideMask = Server ? SCHAN_SUPPORTED_SERVER : SCHAN_SUPPORTED_CLIENT;

    SchanReadProtocolConfig(&Enabled, &DisabledByDefault);

    if (Requested)
        return Requested & Enabled & SideMask;
    return Enabled & ~DisabledByDefault & ~Disabled & SideMask;
}

static
VOID
SchanCollectChain(
    _Inout_ PSCHAN_CRED Cred,
    _In_ BOOLEAN SendRoot)
{
    CERT_CHAIN_PARA Para;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    PCERT_SIMPLE_CHAIN Simple;
    ULONG i, Count, Last;

    ZeroMemory(&Para, sizeof(Para));
    Para.cbSize = sizeof(Para);

    if (!CertGetCertificateChain(NULL, Cred->Cert, NULL, Cred->Cert->hCertStore, &Para,
                                 CERT_CHAIN_CACHE_END_CERT, NULL, &Chain))
    {
        return;
    }

    if (Chain->cChain && Chain->rgpChain[0]->cElement > 1)
    {
        Simple = Chain->rgpChain[0];
        Last = Simple->cElement;

        /* The root stays home unless the caller asked otherwise */
        if (!SendRoot && (Simple->rgpElement[Last - 1]->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED))
            Last -= 1;

        Count = Last - 1;
        if (Count)
        {
            Cred->Chain = SchanAlloc(Count * sizeof(*Cred->Chain));
            if (Cred->Chain)
            {
                for (i = 0; i < Count; i++)
                    Cred->Chain[i] = CertDuplicateCertificateContext(Simple->rgpElement[i + 1]->pCertContext);
                Cred->ChainCount = Count;
            }
        }
    }

    CertFreeCertificateChain(Chain);
}

static
SECURITY_STATUS
SchanBindCertificate(
    _Inout_ PSCHAN_CRED Cred,
    _In_ PCCERT_CONTEXT Cert)
{
    SECURITY_STATUS Status;

    Status = SchanPrivKeyOpen(Cert, &Cred->Key);
    if (Status != SEC_E_OK)
        return Status;

    Cred->Cert = CertDuplicateCertificateContext(Cert);
    Cred->Expiry.LowPart = Cert->pCertInfo->NotAfter.dwLowDateTime;
    Cred->Expiry.HighPart = Cert->pCertInfo->NotAfter.dwHighDateTime;
    SchanCollectChain(Cred, (Cred->Flags & SCH_SEND_ROOT_CERT) != 0);
    return SEC_E_OK;
}

VOID
SchanCredRelease(
    _In_ PSCHAN_CRED Cred)
{
    ULONG i;

    for (i = 0; i < Cred->ChainCount; i++)
        CertFreeCertificateContext(Cred->Chain[i]);
    SchanFree(Cred->Chain);
    SchanPrivKeyClose(&Cred->Key);
    if (Cred->Cert)
        CertFreeCertificateContext(Cred->Cert);
    SchanFree(Cred->Algs);
    SchanFree(Cred);
}

SECURITY_STATUS
SchanAcquireCredentials(
    _In_ ULONG CredUse,
    _In_opt_ PVOID AuthData,
    _Out_ PSCHAN_CRED *Result,
    _Out_opt_ PTimeStamp Expiry)
{
    BOOLEAN Server = (CredUse & SECPKG_CRED_OUTBOUND) == 0;
    DWORD Version = AuthData ? *(PDWORD)AuthData : 0;
    DWORD Requested = 0, Disabled = 0, CredCount = 0, i;
    PCCERT_CONTEXT *Certs = NULL;
    PSCHAN_CRED Cred;
    SECURITY_STATUS Status;

    *Result = NULL;

    if (!(CredUse & (SECPKG_CRED_INBOUND | SECPKG_CRED_OUTBOUND)))
        return SEC_E_UNKNOWN_CREDENTIALS;

    if (AuthData && Version != SCH_CRED_V3 && Version != SCHANNEL_CRED_VERSION &&
        Version != SCH_CREDENTIALS_VERSION)
    {
        return SEC_E_UNKNOWN_CREDENTIALS;
    }

    Cred = SchanAlloc(sizeof(*Cred));
    if (!Cred)
        return SEC_E_INSUFFICIENT_MEMORY;

    Cred->Header.RefCount = 1;
    Cred->Header.Type = SCHAN_HANDLE_CRED;
    Cred->Use = Server ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND;
    Cred->Expiry.QuadPart = SCHAN_DEFAULT_EXPIRY;

    if (Version == SCH_CREDENTIALS_VERSION)
    {
        PSCH_CREDENTIALS Sch = AuthData;

        CredCount = Sch->cCreds;
        Certs = Sch->paCred;
        Cred->Flags = Sch->dwFlags;
        for (i = 0; i < Sch->cTlsParameters && Sch->pTlsParameters; i++)
        {
            if (!Sch->pTlsParameters[i].cAlpnIds)
                Disabled |= Sch->pTlsParameters[i].grbitDisabledProtocols;
        }
    }
    else if (AuthData)
    {
        PSCHANNEL_CRED Sc = AuthData;

        CredCount = Sc->cCreds;
        Certs = Sc->paCred;
        Cred->Flags = Sc->dwFlags;
        Requested = Sc->grbitEnabledProtocols;
        Cred->MinStrength = Sc->dwMinimumCipherStrength;
        Cred->MaxStrength = Sc->dwMaximumCipherStrength;

        if (Sc->cSupportedAlgs && Sc->palgSupportedAlgs)
        {
            Cred->Algs = SchanAlloc(Sc->cSupportedAlgs * sizeof(ALG_ID));
            if (!Cred->Algs)
            {
                SchanCredRelease(Cred);
                return SEC_E_INSUFFICIENT_MEMORY;
            }
            CopyMemory(Cred->Algs, Sc->palgSupportedAlgs, Sc->cSupportedAlgs * sizeof(ALG_ID));
            Cred->AlgCount = Sc->cSupportedAlgs;
        }
    }

    if (CredCount > SCHAN_MAX_CREDS)
    {
        SchanCredRelease(Cred);
        return SEC_E_INSUFFICIENT_MEMORY;
    }

    Requested &= Server ? SCHAN_PROT_SERVER_MASK : SCHAN_PROT_CLIENT_MASK;
    Cred->Protocols = SchanResolveProtocols(Server, Requested, Disabled);
    if (!Cred->Protocols)
    {
        SchanCredRelease(Cred);
        return SEC_E_ALGORITHM_MISMATCH;
    }

    if (CredCount && Certs && Certs[0])
    {
        Status = SchanBindCertificate(Cred, Certs[0]);
        if (Status != SEC_E_OK)
        {
            SchanCredRelease(Cred);
            return Status;
        }
    }
    else if (Server)
    {
        /* No default machine certificate lookup */
        SchanCredRelease(Cred);
        return SEC_E_NO_CREDENTIALS;
    }

    if (Expiry)
    {
        Expiry->LowPart = Cred->Expiry.LowPart;
        Expiry->HighPart = Cred->Expiry.HighPart;
    }

    *Result = Cred;
    return SEC_E_OK;
}

SECURITY_STATUS
SEC_ENTRY
SchanAcquireCredentialsHandleW(
    _In_opt_ SEC_WCHAR *Principal,
    _In_opt_ SEC_WCHAR *Package,
    _In_ ULONG CredentialUse,
    _In_opt_ PVOID LogonId,
    _In_opt_ PVOID AuthData,
    _In_opt_ SEC_GET_KEY_FN GetKeyFn,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PCredHandle Credential,
    _Out_opt_ PTimeStamp Expiry)
{
    PSCHAN_CRED Cred;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Principal);
    UNREFERENCED_PARAMETER(Package);
    UNREFERENCED_PARAMETER(LogonId);
    UNREFERENCED_PARAMETER(GetKeyFn);
    UNREFERENCED_PARAMETER(GetKeyArgument);

    if (!Credential)
        return SEC_E_INVALID_HANDLE;

    Status = SchanAcquireCredentials(CredentialUse, AuthData, &Cred, Expiry);
    if (Status != SEC_E_OK)
        return Status;

    if (!SchanHandleInsert(&Cred->Header, Credential))
    {
        SchanCredRelease(Cred);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    return SEC_E_OK;
}

SECURITY_STATUS
SEC_ENTRY
SchanAcquireCredentialsHandleA(
    _In_opt_ SEC_CHAR *Principal,
    _In_opt_ SEC_CHAR *Package,
    _In_ ULONG CredentialUse,
    _In_opt_ PVOID LogonId,
    _In_opt_ PVOID AuthData,
    _In_opt_ SEC_GET_KEY_FN GetKeyFn,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PCredHandle Credential,
    _Out_opt_ PTimeStamp Expiry)
{
    UNREFERENCED_PARAMETER(Principal);
    UNREFERENCED_PARAMETER(Package);

    return SchanAcquireCredentialsHandleW(NULL, NULL, CredentialUse, LogonId, AuthData,
                                          GetKeyFn, GetKeyArgument, Credential, Expiry);
}

SECURITY_STATUS
SEC_ENTRY
SchanFreeCredentialsHandle(
    _In_ PCredHandle Credential)
{
    PSCHAN_OBJECT Object;

    if (!Credential)
        return SEC_E_INVALID_HANDLE;

    Object = SchanHandleRemove(Credential, SCHAN_HANDLE_CRED);
    if (!Object)
        return SEC_E_INVALID_HANDLE;

    SchanObjectRelease(Object);
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanQueryCredential(
    _In_ PCredHandle Credential,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    PSCHAN_CRED Cred;
    SECURITY_STATUS Status = SEC_E_OK;

    if (!Buffer)
        return SEC_E_INVALID_PARAMETER;

    Cred = (PSCHAN_CRED)SchanHandleReference(Credential, SCHAN_HANDLE_CRED);
    if (!Cred)
        return SEC_E_INVALID_HANDLE;

    switch (Attribute)
    {
        case SECPKG_ATTR_SUPPORTED_ALGS:
        {
            PSecPkgCred_SupportedAlgs Algs = Buffer;

            Algs->palgSupportedAlgs = SchanAlloc(sizeof(SchanSupportedAlgs));
            if (!Algs->palgSupportedAlgs)
            {
                Status = SEC_E_INSUFFICIENT_MEMORY;
                break;
            }
            CopyMemory(Algs->palgSupportedAlgs, SchanSupportedAlgs, sizeof(SchanSupportedAlgs));
            Algs->cSupportedAlgs = ARRAYSIZE(SchanSupportedAlgs);
            break;
        }

        case SECPKG_ATTR_CIPHER_STRENGTHS:
        {
            PSecPkgCred_CipherStrengths Strengths = Buffer;

            Strengths->dwMinimumCipherStrength = 128;
            Strengths->dwMaximumCipherStrength = 256;
            break;
        }

        case SECPKG_ATTR_SUPPORTED_PROTOCOLS:
            ((PSecPkgCred_SupportedProtocols)Buffer)->grbitProtocol = Cred->Protocols;
            break;

        default:
            Status = SEC_E_UNSUPPORTED_FUNCTION;
            break;
    }

    SchanObjectRelease(&Cred->Header);
    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanQueryCredentialsAttributesW(
    _In_ PCredHandle Credential,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    return SchanQueryCredential(Credential, Attribute, Buffer);
}

SECURITY_STATUS
SEC_ENTRY
SchanQueryCredentialsAttributesA(
    _In_ PCredHandle Credential,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    return SchanQueryCredential(Credential, Attribute, Buffer);
}
