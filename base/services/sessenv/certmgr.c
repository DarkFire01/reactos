/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Self signed certificate of the Remote Desktop listeners
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sessenv.h"

#define NDEBUG
#include <debug.h>

/* A certificate this close to its end is replaced */
#define SE_CERT_RENEW_DAYS          30

/* How long a new certificate is valid, 182 days in 100 ns units */
#define SE_CERT_LIFETIME            157248000000000ULL
#define SE_ONE_DAY                  864000000000ULL

/* Default and upper limit of CertRefreshInterval, in minutes */
#define SE_REFRESH_DEFAULT_MINUTES  720
#define SE_REFRESH_MAX_MINUTES      43200

#define SE_SHA1_SIZE                20
#define SE_KEY_CONTAINERS           9
#define SE_RSA_KEY_BITS             2048

/* Property that marks the certificate as the one this service made */
#define SE_CERT_MARKER_PROP_ID      0x8000
static const CHAR SeCertMarker[] = "TERMSRV_SELF_SIGNED_CERTIFICATE";

/* Readers of the private key: NetworkService runs TermService */
#define SE_KEY_READ_ACCESS          0x00120089

static const WCHAR SeDefaultStoreName[] = L"Remote Desktop";
static const WCHAR SeServerAuthOid[] = L"1.3.6.1.5.5.7.3.1";

/* GLOBALS ******************************************************************/

static HANDLE SeStopEvent;
static HANDLE SeUpdateEvent;
static HANDLE SeCertThread;
static WCHAR SeFqdn[MAX_PATH];

/* FUNCTIONS ****************************************************************/

static
HRESULT
SeLastError(VOID)
{
    DWORD Error = GetLastError();

    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

/* The certificate hash TermService looks for, 20 bytes and not all zero */
static
HRESULT
SeReadCertHash(
    _Out_writes_bytes_(SE_SHA1_SIZE) PBYTE Hash)
{
    DWORD Size = SE_SHA1_SIZE, Type, Index;
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SE_KEY_WINSTATIONS, 0, KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Error = RegQueryValueExW(Key, L"SelfSignedCertificate", NULL, &Type, Hash, &Size);
    RegCloseKey(Key);

    if (Error == ERROR_MORE_DATA)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    if (Type != REG_BINARY || Size != SE_SHA1_SIZE)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    for (Index = 0; Index < SE_SHA1_SIZE; Index++)
    {
        if (Hash[Index])
            return S_OK;
    }

    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static
HRESULT
SePutCertHash(
    _In_reads_bytes_opt_(Size) const BYTE *Hash,
    _In_ DWORD Size)
{
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SE_KEY_WINSTATIONS, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    if (Hash && Size)
        Error = RegSetValueExW(Key, L"SelfSignedCertificate", 0, REG_BINARY, Hash, Size);
    else
        Error = RegDeleteValueW(Key, L"SelfSignedCertificate");

    RegCloseKey(Key);
    return HRESULT_FROM_WIN32(Error);
}

static
VOID
SeGetStoreName(
    _Out_writes_(Count) PWSTR Name,
    _In_ DWORD Count)
{
    DWORD Size = (Count - 1) * sizeof(WCHAR), Type;
    HKEY Key;
    LONG Error = ERROR_FILE_NOT_FOUND;

    ZeroMemory(Name, Count * sizeof(WCHAR));

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SE_KEY_WINSTATIONS, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        Error = RegQueryValueExW(Key, L"SelfSignedCertStore", NULL, &Type, (PBYTE)Name, &Size);
        if (Error == ERROR_SUCCESS && Type != REG_SZ)
            Error = ERROR_INVALID_DATA;
        RegCloseKey(Key);
    }

    if (Error != ERROR_SUCCESS || !Name[0])
        StringCchCopyW(Name, Count, SeDefaultStoreName);
}

static
HRESULT
SeSetStoreName(
    _In_ PCWSTR Name)
{
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SE_KEY_WINSTATIONS, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Error = RegSetValueExW(Key,
                           L"SelfSignedCertStore",
                           0,
                           REG_SZ,
                           (const BYTE *)Name,
                           (DWORD)((wcslen(Name) + 1) * sizeof(WCHAR)));
    RegCloseKey(Key);
    return HRESULT_FROM_WIN32(Error);
}

static
HCERTSTORE
SeOpenStore(
    _In_ PCWSTR StoreName,
    _In_ BOOL MustExist)
{
    DWORD Flags = CERT_SYSTEM_STORE_LOCAL_MACHINE;

    if (MustExist)
        Flags |= CERT_STORE_OPEN_EXISTING_FLAG;

    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, Flags, StoreName);
}

static
PCCERT_CONTEXT
SeFindCert(
    _In_ HCERTSTORE Store,
    _In_reads_bytes_(SE_SHA1_SIZE) const BYTE *Hash)
{
    CRYPT_HASH_BLOB Blob;

    Blob.cbData = SE_SHA1_SIZE;
    Blob.pbData = (PBYTE)Hash;

    return CertFindCertificateInStore(Store,
                                      X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                      0,
                                      CERT_FIND_SHA1_HASH,
                                      &Blob,
                                      NULL);
}

static
HRESULT
SeDeleteCert(
    _In_ PCWSTR StoreName,
    _In_reads_bytes_(SE_SHA1_SIZE) const BYTE *Hash)
{
    PCCERT_CONTEXT Cert;
    HCERTSTORE Store;
    HRESULT Result = S_OK;

    Store = SeOpenStore(StoreName, TRUE);
    if (!Store)
        return SeLastError();

    Cert = SeFindCert(Store, Hash);
    if (!Cert || !CertDeleteCertificateFromStore(Cert))
        Result = SeLastError();

    CertCloseStore(Store, 0);
    return Result;
}

static
BOOL
SeCertHasMachineKey(
    _In_ PCCERT_CONTEXT Cert)
{
    PCRYPT_KEY_PROV_INFO Info;
    DWORD Size = 0;
    BOOL Machine = FALSE;

    if (!CertGetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, NULL, &Size) || !Size)
        return FALSE;

    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Info)
        return FALSE;

    if (CertGetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, Info, &Size))
        Machine = (Info->dwFlags & CRYPT_MACHINE_KEYSET) != 0;

    HeapFree(GetProcessHeap(), 0, Info);
    return Machine;
}

static
BOOL
SeCertNameIs(
    _In_ PCCERT_CONTEXT Cert,
    _In_ PCWSTR Name)
{
    WCHAR Subject[MAX_PATH];

    if (CertGetNameStringW(Cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, Subject, ARRAYSIZE(Subject)) <= 1)
        return FALSE;

    return !_wcsicmp(Subject, Name);
}

/* Whole days from now until the certificate runs out */
static
LONGLONG
SeDaysLeft(
    _In_ PCCERT_CONTEXT Cert)
{
    ULARGE_INTEGER Now, End;
    FILETIME Current;

    GetSystemTimeAsFileTime(&Current);
    Now.LowPart = Current.dwLowDateTime;
    Now.HighPart = Current.dwHighDateTime;
    End.LowPart = Cert->pCertInfo->NotAfter.dwLowDateTime;
    End.HighPart = Cert->pCertInfo->NotAfter.dwHighDateTime;

    if (End.QuadPart <= Now.QuadPart)
        return 0;

    return (LONGLONG)((End.QuadPart - Now.QuadPart) / SE_ONE_DAY);
}

/**
 * @brief
 * The current certificate is kept while it is in its store, not archived,
 * issued to this machine, backed by a machine key and valid for more than
 * the renew threshold.
 */
static
HRESULT
SeCertNeedsUpdate(
    _In_reads_bytes_(SE_SHA1_SIZE) const BYTE *Hash,
    _In_ PCWSTR StoreName,
    _In_ ULONG RenewDays,
    _Out_ PBOOL NeedsUpdate)
{
    PCCERT_CONTEXT Cert;
    HCERTSTORE Store;
    DWORD Size = 0;

    *NeedsUpdate = TRUE;

    Store = SeOpenStore(StoreName, TRUE);
    if (!Store)
        return S_OK;

    Cert = SeFindCert(Store, Hash);
    CertCloseStore(Store, 0);
    if (!Cert)
        return S_OK;

    if (CertGetCertificateContextProperty(Cert, CERT_ARCHIVED_PROP_ID, NULL, &Size))
        goto Done;

    if (!SeCertNameIs(Cert, SeFqdn) || !SeCertHasMachineKey(Cert))
        goto Done;

    if (CertVerifyTimeValidity(NULL, Cert->pCertInfo) != 0)
        goto Done;

    *NeedsUpdate = SeDaysLeft(Cert) <= (LONGLONG)RenewDays;

Done:
    CertFreeCertificateContext(Cert);
    return S_OK;
}

/* Opens the machine key container, making it when it is not there */
static
HRESULT
SeAcquireContainer(
    _Out_ HCRYPTPROV *Provider,
    _In_ PCWSTR Container,
    _In_ PCWSTR ProviderName,
    _In_ DWORD ProviderType)
{
    *Provider = 0;

    if (CryptAcquireContextW(Provider, Container, ProviderName, ProviderType, CRYPT_MACHINE_KEYSET))
        return S_OK;

    if (GetLastError() != (DWORD)NTE_BAD_KEYSET)
        return SeLastError();

    if (CryptAcquireContextW(Provider, Container, ProviderName, ProviderType, CRYPT_MACHINE_KEYSET | CRYPT_NEWKEYSET))
        return S_OK;

    return SeLastError();
}

/* Picks TSSecKeySet1 to 9, the first one that can be emptied or made */
static
HRESULT
SePickContainer(
    _Out_writes_(Count) PWSTR Container,
    _In_ DWORD Count)
{
    HCRYPTPROV Provider;
    HRESULT Result = E_FAIL;
    ULONG Index;

    for (Index = 1; Index <= SE_KEY_CONTAINERS; Index++)
    {
        Result = StringCchPrintfW(Container, Count, L"TSSecKeySet%lu", Index);
        if (FAILED(Result))
            return Result;

        /* A container of an earlier certificate is wiped first */
        Provider = 0;
        if (CryptAcquireContextW(&Provider, Container, MS_ENHANCED_PROV_W, PROV_RSA_FULL,
                                 CRYPT_MACHINE_KEYSET | CRYPT_DELETEKEYSET))
        {
            return S_OK;
        }

        Result = SeAcquireContainer(&Provider, Container, MS_ENHANCED_PROV_W, PROV_RSA_FULL);
        if (Provider)
            CryptReleaseContext(Provider, 0);
        if (SUCCEEDED(Result))
            return S_OK;
    }

    return Result;
}

/* EKU server authentication and key usage for key and data encipherment */
static
HRESULT
SeBuildExtensions(
    _Out_writes_(2) CERT_EXTENSION *Extensions)
{
    CHAR ServerAuth[32];
    LPSTR Usages[1];
    CERT_ENHKEY_USAGE Eku;
    CRYPT_BIT_BLOB KeyUsage;
    BYTE KeyUsageBits = CERT_KEY_ENCIPHERMENT_KEY_USAGE | CERT_DATA_ENCIPHERMENT_KEY_USAGE;

    ZeroMemory(Extensions, 2 * sizeof(*Extensions));
    WideCharToMultiByte(CP_ACP, 0, SeServerAuthOid, -1, ServerAuth, sizeof(ServerAuth), NULL, NULL);

    Usages[0] = ServerAuth;
    Eku.cUsageIdentifier = 1;
    Eku.rgpszUsageIdentifier = Usages;

    Extensions[0].pszObjId = szOID_ENHANCED_KEY_USAGE;
    Extensions[0].fCritical = FALSE;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &Eku, CRYPT_ENCODE_ALLOC_FLAG, NULL,
                             &Extensions[0].Value.pbData, &Extensions[0].Value.cbData))
    {
        return SeLastError();
    }

    KeyUsage.cbData = 1;
    KeyUsage.pbData = &KeyUsageBits;
    KeyUsage.cUnusedBits = 0;

    Extensions[1].pszObjId = szOID_KEY_USAGE;
    Extensions[1].fCritical = FALSE;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_KEY_USAGE, &KeyUsage, CRYPT_ENCODE_ALLOC_FLAG, NULL,
                             &Extensions[1].Value.pbData, &Extensions[1].Value.cbData))
    {
        LocalFree(Extensions[0].Value.pbData);
        Extensions[0].Value.pbData = NULL;
        return SeLastError();
    }

    return S_OK;
}

static
VOID
SeFreeExtensions(
    _Inout_updates_(2) CERT_EXTENSION *Extensions)
{
    if (Extensions[0].Value.pbData)
        LocalFree(Extensions[0].Value.pbData);
    if (Extensions[1].Value.pbData)
        LocalFree(Extensions[1].Value.pbData);
}

static
VOID
SeShiftTime(
    _In_ const FILETIME *Base,
    _In_ LONGLONG Delta,
    _Out_ PSYSTEMTIME Result)
{
    ULARGE_INTEGER Value;
    FILETIME Time;

    Value.LowPart = Base->dwLowDateTime;
    Value.HighPart = Base->dwHighDateTime;
    Value.QuadPart += Delta;
    Time.dwLowDateTime = Value.LowPart;
    Time.dwHighDateTime = Value.HighPart;
    FileTimeToSystemTime(&Time, Result);
}

/**
 * @brief
 * Signs the certificate for CN=<FQDN> with the new key. The enhanced
 * provider has no SHA-256 here, the AES one on the same container does.
 */
static
PCCERT_CONTEXT
SeSignCertificate(
    _In_ HCRYPTPROV Provider,
    _In_ PCWSTR Container,
    _In_ PCERT_NAME_BLOB Subject,
    _In_ CERT_EXTENSION *Extensions)
{
    CRYPT_ALGORITHM_IDENTIFIER Algorithm;
    CRYPT_KEY_PROV_INFO KeyInfo;
    CERT_EXTENSIONS ExtensionList;
    SYSTEMTIME Start, End;
    HCRYPTPROV Signer = 0;
    PCCERT_CONTEXT Cert;
    FILETIME Now;

    ZeroMemory(&Algorithm, sizeof(Algorithm));
    Algorithm.pszObjId = szOID_RSA_SHA256RSA;

    GetSystemTimeAsFileTime(&Now);
    SeShiftTime(&Now, -(LONGLONG)SE_ONE_DAY, &Start);
    SeShiftTime(&Now, (LONGLONG)SE_CERT_LIFETIME, &End);

    ZeroMemory(&KeyInfo, sizeof(KeyInfo));
    KeyInfo.pwszContainerName = (LPWSTR)Container;
    KeyInfo.pwszProvName = (LPWSTR)MS_ENHANCED_PROV_W;
    KeyInfo.dwProvType = PROV_RSA_FULL;
    KeyInfo.dwFlags = CRYPT_MACHINE_KEYSET;
    KeyInfo.dwKeySpec = AT_KEYEXCHANGE;

    ExtensionList.cExtension = 2;
    ExtensionList.rgExtension = Extensions;

    Cert = CertCreateSelfSignCertificate(Provider, Subject, 0, &KeyInfo, &Algorithm, &Start, &End, &ExtensionList);
    if (Cert)
        return Cert;

    DPRINT1("SessEnv: signing with the enhanced provider failed, %lu\n", GetLastError());

    if (FAILED(SeAcquireContainer(&Signer, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES)))
        return NULL;

    Cert = CertCreateSelfSignCertificate(Signer, Subject, 0, &KeyInfo, &Algorithm, &Start, &End, &ExtensionList);
    CryptReleaseContext(Signer, 0);
    return Cert;
}

/**
 * @brief
 * Lets NetworkService read the private key. The key security of the CSP is
 * used when it has one, else the registry key that holds the container.
 */
static
BOOL
SeAclKeyForNetworkService(
    _In_ HCRYPTPROV Provider,
    _In_ PCWSTR Container)
{
    EXPLICIT_ACCESS_W Access;
    PSECURITY_DESCRIPTOR Descriptor = NULL, NewDescriptor = NULL;
    PACL Dacl = NULL, NewDacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE, Done = FALSE;
    WCHAR Path[MAX_PATH];
    PSID NetworkService = NULL;
    DWORD Size = 0, Error;

    if (!ConvertStringSidToSidW(L"S-1-5-20", &NetworkService))
        return FALSE;

    ZeroMemory(&Access, sizeof(Access));
    Access.grfAccessPermissions = SE_KEY_READ_ACCESS;
    Access.grfAccessMode = GRANT_ACCESS;
    Access.grfInheritance = NO_INHERITANCE;
    Access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    Access.Trustee.ptstrName = (LPWSTR)NetworkService;

    if (CryptGetProvParam(Provider, PP_KEYSET_SEC_DESCR, NULL, &Size, DACL_SECURITY_INFORMATION) && Size)
    {
        Descriptor = LocalAlloc(LPTR, Size);
        if (Descriptor &&
            CryptGetProvParam(Provider, PP_KEYSET_SEC_DESCR, Descriptor, &Size, DACL_SECURITY_INFORMATION) &&
            GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) &&
            SetEntriesInAclW(1, &Access, Dacl, &NewDacl) == ERROR_SUCCESS)
        {
            NewDescriptor = LocalAlloc(LPTR, SECURITY_DESCRIPTOR_MIN_LENGTH);
            if (NewDescriptor &&
                InitializeSecurityDescriptor(NewDescriptor, SECURITY_DESCRIPTOR_REVISION) &&
                SetSecurityDescriptorDacl(NewDescriptor, TRUE, NewDacl, FALSE))
            {
                Done = CryptSetProvParam(Provider, PP_KEYSET_SEC_DESCR, NewDescriptor, DACL_SECURITY_INFORMATION);
            }
        }
    }

    /* rsaenh keeps machine containers in the registry */
    if (!Done)
    {
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"MACHINE\\Software\\Wine\\Crypto\\RSA\\%s", Container);
        Dacl = NULL;
        if (Descriptor)
            LocalFree(Descriptor);
        Descriptor = NULL;
        if (NewDacl)
            LocalFree(NewDacl);
        NewDacl = NULL;

        Error = GetNamedSecurityInfoW(Path, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION,
                                      NULL, NULL, &Dacl, NULL, &Descriptor);
        if (Error == ERROR_SUCCESS && SetEntriesInAclW(1, &Access, Dacl, &NewDacl) == ERROR_SUCCESS)
        {
            Error = SetNamedSecurityInfoW(Path, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION,
                                          NULL, NULL, NewDacl, NULL);
            Done = Error == ERROR_SUCCESS;
        }
    }

    if (NewDescriptor)
        LocalFree(NewDescriptor);
    if (NewDacl)
        LocalFree(NewDacl);
    if (Descriptor)
        LocalFree(Descriptor);
    LocalFree(NetworkService);
    return Done;
}

/**
 * @brief
 * Makes a new 2048 bit key in a TSSecKeySet container, signs a server
 * authentication certificate for this machine and adds it to the store.
 */
static
HRESULT
SeCreateCertificate(
    _In_ PCWSTR StoreName,
    _Out_writes_bytes_(SE_SHA1_SIZE) PBYTE Hash)
{
    WCHAR Container[32], SubjectString[MAX_PATH + 4];
    CERT_EXTENSION Extensions[2];
    CERT_NAME_BLOB Subject = {0, NULL};
    CRYPT_DATA_BLOB Marker;
    HCRYPTPROV Provider = 0;
    HCRYPTKEY Key = 0;
    PCCERT_CONTEXT Cert = NULL;
    HCERTSTORE Store;
    DWORD HashSize = SE_SHA1_SIZE;
    HRESULT Result;

    ZeroMemory(Extensions, sizeof(Extensions));

    Result = SePickContainer(Container, ARRAYSIZE(Container));
    if (FAILED(Result))
        return Result;

    Result = SeAcquireContainer(&Provider, Container, MS_ENHANCED_PROV_W, PROV_RSA_FULL);
    if (FAILED(Result))
        return Result;

    if (!CryptGenKey(Provider, CALG_RSA_KEYX, SE_RSA_KEY_BITS << 16, &Key))
    {
        Result = SeLastError();
        goto Exit;
    }

    Result = SeBuildExtensions(Extensions);
    if (FAILED(Result))
        goto Exit;

    StringCchPrintfW(SubjectString, ARRAYSIZE(SubjectString), L"CN=%s", SeFqdn);
    if (!CertStrToNameW(X509_ASN_ENCODING, SubjectString, CERT_X500_NAME_STR, NULL, NULL, &Subject.cbData, NULL))
    {
        Result = SeLastError();
        goto Exit;
    }

    Subject.pbData = HeapAlloc(GetProcessHeap(), 0, Subject.cbData);
    if (!Subject.pbData)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    if (!CertStrToNameW(X509_ASN_ENCODING, SubjectString, CERT_X500_NAME_STR, NULL,
                        Subject.pbData, &Subject.cbData, NULL))
    {
        Result = SeLastError();
        goto Exit;
    }

    Cert = SeSignCertificate(Provider, Container, &Subject, Extensions);
    if (!Cert)
    {
        Result = SeLastError();
        goto Exit;
    }

    Marker.cbData = sizeof(SeCertMarker);
    Marker.pbData = (PBYTE)SeCertMarker;
    if (!CertSetCertificateContextProperty(Cert, SE_CERT_MARKER_PROP_ID, 0, &Marker))
    {
        Result = SeLastError();
        goto Exit;
    }

    Store = SeOpenStore(StoreName, FALSE);
    if (!Store)
    {
        Result = SeLastError();
        goto Exit;
    }

    if (!CertAddCertificateContextToStore(Store, Cert, CERT_STORE_ADD_REPLACE_EXISTING, NULL))
        Result = SeLastError();
    CertCloseStore(Store, 0);
    if (FAILED(Result))
        goto Exit;

    if (!CertGetCertificateContextProperty(Cert, CERT_SHA1_HASH_PROP_ID, Hash, &HashSize) || HashSize != SE_SHA1_SIZE)
    {
        Result = SeLastError();
        goto Exit;
    }

    if (!SeAclKeyForNetworkService(Provider, Container))
    {
        DPRINT1("SessEnv: NetworkService could not be given the key of %S\n", Container);
        SeDeleteCert(StoreName, Hash);
        Result = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }

Exit:
    if (Cert)
        CertFreeCertificateContext(Cert);
    if (Subject.pbData)
        HeapFree(GetProcessHeap(), 0, Subject.pbData);
    SeFreeExtensions(Extensions);
    if (Key)
        CryptDestroyKey(Key);
    if (Provider)
        CryptReleaseContext(Provider, 0);
    return Result;
}

/**
 * @brief
 * Keeps the self signed certificate of the listeners current. A new one
 * replaces the old one in the store and in WinStations.
 */
static
HRESULT
SeUpdateSelfSignedCertificate(VOID)
{
    BYTE OldHash[SE_SHA1_SIZE], NewHash[SE_SHA1_SIZE];
    WCHAR StoreName[MAX_PATH];
    BOOL HaveOld, NeedsUpdate = TRUE;
    HRESULT Result;

    Result = SeReadCertHash(OldHash);
    if (FAILED(Result) &&
        Result != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) &&
        Result != HRESULT_FROM_WIN32(ERROR_INVALID_DATA))
    {
        return Result;
    }
    HaveOld = SUCCEEDED(Result);

    SeGetStoreName(StoreName, ARRAYSIZE(StoreName));

    if (HaveOld)
    {
        Result = SeCertNeedsUpdate(OldHash, StoreName, SE_CERT_RENEW_DAYS, &NeedsUpdate);
        if (FAILED(Result) || !NeedsUpdate)
            return Result;
    }

    Result = SeCreateCertificate(StoreName, NewHash);
    if (FAILED(Result))
    {
        DPRINT1("SessEnv: the self signed certificate could not be made, 0x%08lx\n", Result);
        return Result;
    }

    Result = SePutCertHash(NewHash, sizeof(NewHash));
    if (SUCCEEDED(Result))
        Result = SeSetStoreName(StoreName);

    if (FAILED(Result))
    {
        SeDeleteCert(StoreName, NewHash);
        return Result;
    }

    if (HaveOld)
        SeDeleteCert(StoreName, OldHash);

    DPRINT1("SessEnv: new self signed certificate for %S in \"%S\"\n", SeFqdn, StoreName);
    return S_OK;
}

/* CertRefreshInterval of WinStations in minutes, 0 means never */
static
DWORD
SeRefreshInterval(VOID)
{
    DWORD Minutes, Size = sizeof(Minutes), Type;
    HKEY Key;
    LONG Error;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SE_KEY_WINSTATIONS, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return SE_REFRESH_DEFAULT_MINUTES * 60000;

    Error = RegQueryValueExW(Key, L"CertRefreshInterval", NULL, &Type, (PBYTE)&Minutes, &Size);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS || Type != REG_DWORD)
        return SE_REFRESH_DEFAULT_MINUTES * 60000;

    if (!Minutes)
        return INFINITE;

    return min(Minutes, SE_REFRESH_MAX_MINUTES) * 60000;
}

static
DWORD
WINAPI
SeCertThreadProc(
    _In_ PVOID Context)
{
    HANDLE Events[2];
    DWORD Count = 1;

    UNREFERENCED_PARAMETER(Context);

    Events[0] = SeStopEvent;
    if (SeUpdateEvent)
        Events[Count++] = SeUpdateEvent;

    do
    {
        SeUpdateSelfSignedCertificate();
    } while (WaitForMultipleObjects(Count, Events, FALSE, SeRefreshInterval()) != WAIT_OBJECT_0);

    return 0;
}

/* Others may ask for a refresh through this event */
static
VOID
SeCreateUpdateEvent(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_ATTRIBUTES Attributes;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:SYD:(A;;GA;;;SY)(A;;0x0002;;;NS)",
                                                              SDDL_REVISION_1,
                                                              &Descriptor,
                                                              NULL))
    {
        return;
    }

    Attributes.nLength = sizeof(Attributes);
    Attributes.lpSecurityDescriptor = Descriptor;
    Attributes.bInheritHandle = FALSE;

    SetLastError(ERROR_SUCCESS);
    SeUpdateEvent = CreateEventW(&Attributes, FALSE, FALSE, L"Local\\TS Certificate Update Event");
    if (SeUpdateEvent && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(SeUpdateEvent);
        SeUpdateEvent = NULL;
    }

    LocalFree(Descriptor);
}

DWORD
SeCertManagerStart(
    _In_ HANDLE StopEvent)
{
    DWORD Length = ARRAYSIZE(SeFqdn);

    SeStopEvent = StopEvent;

    if (!GetComputerNameExW(ComputerNameDnsFullyQualified, SeFqdn, &Length))
        return GetLastError();

    SeCreateUpdateEvent();

    SeCertThread = CreateThread(NULL, 0, SeCertThreadProc, NULL, 0, NULL);
    if (!SeCertThread)
        return GetLastError();

    return ERROR_SUCCESS;
}

VOID
SeCertManagerStop(VOID)
{
    if (SeCertThread)
    {
        WaitForSingleObject(SeCertThread, 30000);
        CloseHandle(SeCertThread);
        SeCertThread = NULL;
    }

    if (SeUpdateEvent)
    {
        CloseHandle(SeUpdateEvent);
        SeUpdateEvent = NULL;
    }
}
