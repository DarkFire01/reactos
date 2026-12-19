/*
 * PROJECT:     ReactOS crypt32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     PFX import into certificate stores and CAPI or CNG key containers
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include <stdarg.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ncrypt.h>

#include "wine/debug.h"
#include "crypt32_private.h"
#include "cngkey.h"
#include "pkcs12.h"

WINE_DEFAULT_DEBUG_CHANNEL(crypt);

/* Import flag reserved for PFXVerifyPassword: parse and check only */
#define PFX_IMPORT_VERIFY_ONLY      0x10000000

/* Flags PFXImportCertStore rejects */
#define PFX_IMPORT_INVALID_FLAGS    0xEFEC208C

/* Flags that force or prefer the CNG key storage provider */
#define PFX_CNG_FLAGS               (PKCS12_PREFER_CNG_KSP | PKCS12_ALWAYS_CNG_KSP)

/* Password length past which a shortened retry is made, in bytes */
#define PFX_LONG_PASSWORD_BYTES     0x42
#define PFX_SHORT_PASSWORD_CHARS    32

#define HRESULT_FROM_LAST_ERROR(Error) \
    (((LONG)(Error) > 0) ? (((Error) & 0xFFFF) | 0x80070000) : (Error))

/** One private key on its way into a key container. */
typedef struct _PFX_IMPORT_KEY
{
    HCRYPTPROV CapiProvider;
    NCRYPT_KEY_HANDLE CngKey;
    CRYPT_KEY_PROV_INFO ProvInfo;
    const PFX_KEY_ENTRY *Entry;
    PCERT_PUBLIC_KEY_INFO PublicKey;
    BOOL UseCapi;
    BOOL Persisted;
} PFX_IMPORT_KEY, *PPFX_IMPORT_KEY;

/** One certificate added to the destination store. */
typedef struct _PFX_IMPORT_CERT
{
    PCCERT_CONTEXT Context;
    const PFX_CERT_ENTRY *Entry;
    BOOL Linked;
} PFX_IMPORT_CERT, *PPFX_IMPORT_CERT;

static const WCHAR PfxEphemeralNameProperty[] = L"Ephemeral Name";

static
PWSTR
PfxDuplicateString(
    _In_opt_ PCWSTR Source)
{
    PWSTR Copy;
    SIZE_T Size;

    if (!Source)
        return NULL;

    Size = (lstrlenW(Source) + 1) * sizeof(WCHAR);
    Copy = CryptMemAlloc(Size);
    if (Copy)
        memcpy(Copy, Source, Size);
    return Copy;
}

static
VOID
PfxReplaceString(
    _Inout_ PWSTR *Target,
    _In_opt_ PWSTR Value)
{
    CryptMemFree(*Target);
    *Target = Value;
}

/* Looks a provider name up among the installed CAPI providers. */
static
BOOL
PfxGetCapiProviderType(
    _In_ PCWSTR Name,
    _Out_ DWORD *Type)
{
    DWORD Index;
    DWORD Size;
    DWORD ProvType;
    PWSTR Enumerated;
    BOOL Found = FALSE;

    for (Index = 0; !Found; Index++)
    {
        Size = 0;
        if (!CryptEnumProvidersW(Index, NULL, 0, &ProvType, NULL, &Size) || !Size)
        {
            if (GetLastError() != ERROR_NO_MORE_ITEMS || !Size)
                break;
        }

        Enumerated = CryptMemAlloc(Size + sizeof(WCHAR));
        if (!Enumerated)
            break;

        if (CryptEnumProvidersW(Index, NULL, 0, &ProvType, Enumerated, &Size) && !lstrcmpiW(Enumerated, Name))
        {
            *Type = ProvType;
            Found = TRUE;
        }
        CryptMemFree(Enumerated);
    }
    return Found;
}

static
BOOL
PfxAddFriendlyName(
    _In_ PCCERT_CONTEXT Context,
    _In_ const PFX_BAG_ATTRIBUTES *Attributes)
{
    CRYPT_DATA_BLOB Blob;

    if (!Attributes->FriendlyName)
        return TRUE;

    Blob.pbData = (BYTE *)Attributes->FriendlyName;
    Blob.cbData = (lstrlenW(Attributes->FriendlyName) + 1) * sizeof(WCHAR);
    return CertSetCertificateContextProperty(Context, CERT_FRIENDLY_NAME_PROP_ID, 0, &Blob);
}

/* CAPI key import, RSA keys only */
static
DWORD
PfxImportCapiKey(
    _Inout_ PPFX_IMPORT_KEY Key,
    _In_ DWORD Flags)
{
    CRYPT_DATA_BLOB RsaKey;
    CHAR Oid[64];
    PBYTE Blob = NULL;
    DWORD BlobSize = 0;
    PCWSTR DefaultProvider;
    HCRYPTPROV Scratch;
    HCRYPTKEY Imported;
    DWORD AcquireFlags;
    DWORD One = 1;
    DWORD Status;
    PWSTR NewName;
    BOOL Ok;

    if (!Pkcs12ReadPrivateKeyInfo(&Key->Entry->PrivateKeyInfo, Oid, sizeof(Oid), &RsaKey) ||
        strcmp(Oid, szOID_RSA_RSA))
    {
        return (DWORD)NTE_BAD_ALGID;
    }

    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, PKCS_RSA_PRIVATE_KEY, RsaKey.pbData, RsaKey.cbData,
                             CRYPT_DECODE_ALLOC_FLAG, NULL, &Blob, &BlobSize))
    {
        return HRESULT_FROM_LAST_ERROR(GetLastError());
    }
    if (BlobSize < sizeof(BLOBHEADER) + sizeof(RSAPUBKEY))
    {
        Status = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        goto Cleanup;
    }

    /* Small keys go to the base provider, larger ones to the enhanced one */
    DefaultProvider = ((const RSAPUBKEY *)(Blob + sizeof(BLOBHEADER)))->bitlen <= 1024 ? MS_DEF_PROV_W
                                                                                      : MS_ENHANCED_PROV_W;

    if (Flags & PKCS12_NO_PERSIST_KEY)
    {
        AcquireFlags = CRYPT_VERIFYCONTEXT;
    }
    else
    {
        if (!Key->ProvInfo.pwszContainerName)
        {
            if (!CngNewContainerName(&NewName))
            {
                Status = HRESULT_FROM_LAST_ERROR(GetLastError());
                goto Cleanup;
            }
            Key->ProvInfo.pwszContainerName = NewName;
        }
        AcquireFlags = Key->ProvInfo.dwFlags | CRYPT_NEWKEYSET;
    }
    AcquireFlags |= Flags & PKCS12_IMPORT_SILENT;

    if (!Key->ProvInfo.pwszProvName)
        Key->ProvInfo.pwszProvName = PfxDuplicateString(DefaultProvider);
    if (!Key->ProvInfo.dwProvType)
        Key->ProvInfo.dwProvType = PROV_RSA_FULL;

    Ok = CryptAcquireContextW(&Key->CapiProvider, Key->ProvInfo.pwszContainerName, Key->ProvInfo.pwszProvName,
                              Key->ProvInfo.dwProvType, AcquireFlags);
    if (!Ok && GetLastError() == (DWORD)NTE_EXISTS)
    {
        if (!(Flags & PKCS12_ALLOW_OVERWRITE_KEY))
        {
            if (!CngNewContainerName(&NewName))
            {
                Status = HRESULT_FROM_LAST_ERROR(GetLastError());
                goto Cleanup;
            }
            PfxReplaceString(&Key->ProvInfo.pwszContainerName, NewName);
            Ok = TRUE;
        }
        else
        {
            /* Overwrite: drop the existing container and create it again */
            Ok = CryptAcquireContextW(&Scratch, Key->ProvInfo.pwszContainerName, Key->ProvInfo.pwszProvName,
                                      Key->ProvInfo.dwProvType,
                                      (AcquireFlags & ~CRYPT_NEWKEYSET) | CRYPT_DELETEKEYSET);
        }

        if (Ok)
        {
            Ok = CryptAcquireContextW(&Key->CapiProvider, Key->ProvInfo.pwszContainerName,
                                      Key->ProvInfo.pwszProvName, Key->ProvInfo.dwProvType, AcquireFlags);
        }
    }
    else if (!Ok)
    {
        /* Any other failure retries with the default provider of the type */
        Ok = CryptAcquireContextW(&Key->CapiProvider, Key->ProvInfo.pwszContainerName, NULL, PROV_RSA_FULL,
                                  AcquireFlags);
        if (Ok)
        {
            PfxReplaceString(&Key->ProvInfo.pwszProvName, NULL);
            Key->ProvInfo.dwProvType = PROV_RSA_FULL;
        }
    }

    if (!Ok)
    {
        Key->CapiProvider = 0;
        Status = HRESULT_FROM_LAST_ERROR(GetLastError());
        goto Cleanup;
    }

    if (AcquireFlags & CRYPT_VERIFYCONTEXT)
        CryptSetProvParam(Key->CapiProvider, 50, (const BYTE *)&One, 0);
    Key->ProvInfo.dwFlags = AcquireFlags & ~CRYPT_NEWKEYSET;

    Key->ProvInfo.dwKeySpec = AT_KEYEXCHANGE;
    ((BLOBHEADER *)Blob)->aiKeyAlg = CALG_RSA_KEYX;
    if (!CryptImportKey(Key->CapiProvider, Blob, BlobSize, 0, Flags & (CRYPT_EXPORTABLE | CRYPT_USER_PROTECTED),
                        &Imported))
    {
        Status = HRESULT_FROM_LAST_ERROR(GetLastError());
        CryptReleaseContext(Key->CapiProvider, 0);
        Key->CapiProvider = 0;
        goto Cleanup;
    }
    CryptDestroyKey(Imported);

    if (!(Flags & PKCS12_NO_PERSIST_KEY))
    {
        CryptReleaseContext(Key->CapiProvider, 0);
        Key->CapiProvider = 0;
        Key->Persisted = TRUE;
    }
    Status = ERROR_SUCCESS;

Cleanup:
    if (Blob)
    {
        SecureZeroMemory(Blob, BlobSize);
        LocalFree(Blob);
    }
    return Status;
}

static
DWORD
PfxImportCngKey(
    _Inout_ PPFX_IMPORT_KEY Key,
    _In_ DWORD Flags)
{
    const CNG_API *Api;
    NCRYPT_PROV_HANDLE Provider = 0;
    NCRYPT_KEY_HANDLE Existing;
    NCRYPT_KEY_HANDLE Imported = 0;
    NCRYPT_UI_POLICY UiPolicy;
    NCryptBufferDesc Parameters;
    NCryptBuffer NameBuffer;
    SECURITY_STATUS Status;
    DWORD Silent = (Flags & PKCS12_IMPORT_SILENT) ? NCRYPT_SILENT_FLAG : 0;
    DWORD ImportFlags;
    DWORD Usage;
    DWORD Policy;
    DWORD Got;
    PWSTR NewName;

    Api = CngGetApi();
    if (!Api)
        return HRESULT_FROM_LAST_ERROR(GetLastError());

    if (!Key->ProvInfo.pwszProvName)
        Key->ProvInfo.pwszProvName = PfxDuplicateString(MS_KEY_STORAGE_PROVIDER);
    if (!Key->ProvInfo.pwszProvName)
        return (DWORD)E_OUTOFMEMORY;

    Status = Api->OpenStorageProvider(&Provider, Key->ProvInfo.pwszProvName, Silent);
    if (Status != ERROR_SUCCESS)
        return Status;

    ZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.ulVersion = NCRYPTBUFFER_VERSION;
    Parameters.pBuffers = &NameBuffer;

    if (!(Flags & PKCS12_NO_PERSIST_KEY))
    {
        if (!(Flags & PKCS12_ALLOW_OVERWRITE_KEY))
        {
            /* Never overwrite: an existing or unusable name becomes a fresh one */
            Status = (SECURITY_STATUS)NTE_BAD_KEYSET;
            if (Key->ProvInfo.pwszContainerName)
            {
                Existing = 0;
                Status = Api->OpenKey(Provider, &Existing, Key->ProvInfo.pwszContainerName,
                                      Key->ProvInfo.dwKeySpec, Key->ProvInfo.dwFlags | NCRYPT_SILENT_FLAG);
                if (Status == ERROR_SUCCESS)
                    Api->FreeObject(Existing);
            }

            if (!Key->ProvInfo.pwszContainerName ||
                (Status != (SECURITY_STATUS)NTE_BAD_KEYSET && Status != (SECURITY_STATUS)NTE_NOT_FOUND))
            {
                if (!CngNewContainerName(&NewName))
                {
                    Status = HRESULT_FROM_LAST_ERROR(GetLastError());
                    goto Cleanup;
                }
                PfxReplaceString(&Key->ProvInfo.pwszContainerName, NewName);
            }
        }

        NameBuffer.BufferType = NCRYPTBUFFER_PKCS_KEY_NAME;
        NameBuffer.pvBuffer = Key->ProvInfo.pwszContainerName;
        NameBuffer.cbBuffer = Key->ProvInfo.pwszContainerName ?
                              (lstrlenW(Key->ProvInfo.pwszContainerName) + 1) * sizeof(WCHAR) : 0;
        Parameters.cBuffers = 1;
    }

    ImportFlags = Key->ProvInfo.dwFlags | NCRYPT_DO_NOT_FINALIZE_FLAG | Silent;
    if (Flags & PKCS12_VIRTUAL_ISOLATION_KEY)
        ImportFlags |= NCRYPT_USE_VIRTUAL_ISOLATION_FLAG;

    Status = Api->ImportKey(Provider, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, &Parameters, &Imported,
                            Key->Entry->PrivateKeyInfo.pbData, Key->Entry->PrivateKeyInfo.cbData, ImportFlags);
    if (Status != ERROR_SUCCESS)
    {
        Imported = 0;
        goto Cleanup;
    }

    if (Flags & PKCS12_NO_PERSIST_KEY)
    {
        Usage = NCRYPT_ALLOW_ALL_USAGES;
        Api->SetProperty(Imported, NCRYPT_KEY_USAGE_PROPERTY, (PBYTE)&Usage, sizeof(Usage), 0);
    }
    else
    {
        Usage = 0;
        Status = Api->GetProperty(Imported, NCRYPT_KEY_USAGE_PROPERTY, (PBYTE)&Usage, sizeof(Usage), &Got, 0);
        if (Status != ERROR_SUCCESS)
            goto Cleanup;

        /* Decryption keys may also sign */
        if (Usage & NCRYPT_ALLOW_DECRYPT_FLAG)
        {
            Usage |= NCRYPT_ALLOW_SIGNING_FLAG;
            Api->SetProperty(Imported, NCRYPT_KEY_USAGE_PROPERTY, (PBYTE)&Usage, sizeof(Usage), 0);
        }
    }

    Policy = Flags & CRYPT_EXPORTABLE;
    Status = Api->SetProperty(Imported, NCRYPT_EXPORT_POLICY_PROPERTY, (PBYTE)&Policy, sizeof(Policy), 0);
    if (Status != ERROR_SUCCESS)
        goto Cleanup;

    if (Flags & (CRYPT_USER_PROTECTED | CRYPT_USER_PROTECTED_STRONG))
    {
        ZeroMemory(&UiPolicy, sizeof(UiPolicy));
        UiPolicy.dwVersion = 1;
        UiPolicy.dwFlags = (Flags & CRYPT_USER_PROTECTED_STRONG) ? NCRYPT_UI_FORCE_HIGH_PROTECTION_FLAG
                                                                 : NCRYPT_UI_PROTECT_KEY_FLAG;
        Status = Api->SetProperty(Imported, NCRYPT_UI_POLICY_PROPERTY, (PBYTE)&UiPolicy, sizeof(UiPolicy), 0);
        if (Status != ERROR_SUCCESS)
            goto Cleanup;
    }

    Status = Api->FinalizeKey(Imported, Silent);
    if (Status != ERROR_SUCCESS)
        goto Cleanup;

    if (Flags & PKCS12_NO_PERSIST_KEY)
    {
        Key->CngKey = Imported;
    }
    else
    {
        Api->FreeObject(Imported);
        Key->CngKey = 0;
        Key->Persisted = TRUE;
    }
    Imported = 0;

Cleanup:
    if (Imported)
        Api->FreeObject(Imported);
    if (Provider)
        Api->FreeObject(Provider);
    return Status;
}

/* Imports one key; chooses CAPI or CNG from its provider name and the import flags. */
static
DWORD
PfxImportKey(
    _Inout_ PPFX_IMPORT_KEY Key,
    _In_ DWORD Flags,
    _Out_ BOOL *Fatal)
{
    BOOL NamedProvider;
    BOOL CapiFailed = FALSE;
    DWORD Status = ERROR_SUCCESS;
    DWORD Type;

    *Fatal = FALSE;
    NamedProvider = (Key->ProvInfo.pwszProvName != NULL);

    if (NamedProvider)
    {
        if (PfxGetCapiProviderType(Key->ProvInfo.pwszProvName, &Type))
        {
            if (Flags & (PKCS12_VIRTUAL_ISOLATION_KEY | PKCS12_ALWAYS_CNG_KSP))
            {
                NamedProvider = FALSE;
                PfxReplaceString(&Key->ProvInfo.pwszProvName, NULL);
                Key->ProvInfo.dwProvType = 0;
            }
            else
            {
                Key->ProvInfo.dwProvType = Type;
                Key->UseCapi = TRUE;
            }
        }
    }
    else if (!(Flags & (PKCS12_VIRTUAL_ISOLATION_KEY | PFX_CNG_FLAGS)))
    {
        Key->UseCapi = TRUE;
    }

    if (Key->UseCapi)
    {
        Status = PfxImportCapiKey(Key, Flags);
        if (Status == ERROR_SUCCESS)
            return Status;
        if (Status == (DWORD)HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            *Fatal = TRUE;
            return Status;
        }
        Key->UseCapi = FALSE;
        CapiFailed = TRUE;
    }

    Key->ProvInfo.dwFlags &= CRYPT_MACHINE_KEYSET;
    if (CapiFailed)
    {
        PfxReplaceString(&Key->ProvInfo.pwszProvName, NULL);
        Key->ProvInfo.dwKeySpec = 0;
        Key->ProvInfo.dwProvType = 0;
    }

    Status = PfxImportCngKey(Key, Flags);
    if (Status == ERROR_SUCCESS)
        return Status;
    if (Flags & PKCS12_VIRTUAL_ISOLATION_KEY)
    {
        *Fatal = TRUE;
        return Status;
    }

    /* A named provider that failed gets one more round without its name */
    if (!NamedProvider)
        return Status;

    PfxReplaceString(&Key->ProvInfo.pwszProvName, NULL);
    Key->ProvInfo.dwKeySpec = 0;
    Key->ProvInfo.dwProvType = 0;

    if (!(Flags & (PKCS12_VIRTUAL_ISOLATION_KEY | PFX_CNG_FLAGS)))
    {
        Key->UseCapi = TRUE;
        Status = PfxImportCapiKey(Key, Flags);
        if (Status == ERROR_SUCCESS)
            return Status;
        Key->UseCapi = FALSE;
        if (Status == (DWORD)HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            *Fatal = TRUE;
            return Status;
        }
    }

    Status = PfxImportCngKey(Key, Flags);
    if (Status != ERROR_SUCCESS)
        *Fatal = TRUE;
    return Status;
}

/* Reads the public key of an imported key, reopening persisted keys as needed. */
static
DWORD
PfxGetKeyPublicInfo(
    _Inout_ PPFX_IMPORT_KEY Key,
    _In_ DWORD Flags)
{
    const CNG_API *Api = NULL;
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Handle;
    NCRYPT_PROV_HANDLE Provider = 0;
    NCRYPT_KEY_HANDLE Opened = 0;
    HCRYPTPROV Acquired = 0;
    SECURITY_STATUS Status;
    DWORD Silent = Flags & PKCS12_IMPORT_SILENT;
    DWORD Size = 0;
    DWORD Result = ERROR_SUCCESS;

    Handle = Key->UseCapi ? Key->CapiProvider : Key->CngKey;
    if (!Handle)
    {
        if (!Key->Persisted)
            return (DWORD)E_FAIL;

        if (Key->UseCapi)
        {
            if (!CryptAcquireContextW(&Acquired, Key->ProvInfo.pwszContainerName, Key->ProvInfo.pwszProvName,
                                      Key->ProvInfo.dwProvType, Key->ProvInfo.dwFlags | Silent))
            {
                return HRESULT_FROM_LAST_ERROR(GetLastError());
            }
            Handle = Acquired;
        }
        else
        {
            Api = CngGetApi();
            if (!Api)
                return HRESULT_FROM_LAST_ERROR(GetLastError());

            Status = Api->OpenStorageProvider(&Provider, Key->ProvInfo.pwszProvName, Silent);
            if (Status == ERROR_SUCCESS)
            {
                Status = Api->OpenKey(Provider, &Opened, Key->ProvInfo.pwszContainerName, Key->ProvInfo.dwKeySpec,
                                      Key->ProvInfo.dwFlags | Silent);
            }
            if (Status != ERROR_SUCCESS)
            {
                Result = Status;
                goto Cleanup;
            }
            Handle = Opened;
        }
    }

    if (!CryptExportPublicKeyInfoEx(Handle, Key->ProvInfo.dwKeySpec, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, NULL,
                                    0, NULL, NULL, &Size))
    {
        Result = HRESULT_FROM_LAST_ERROR(GetLastError());
        goto Cleanup;
    }

    Key->PublicKey = CryptMemAlloc(Size);
    if (!Key->PublicKey)
    {
        Result = (DWORD)E_OUTOFMEMORY;
        goto Cleanup;
    }

    if (!CryptExportPublicKeyInfoEx(Handle, Key->ProvInfo.dwKeySpec, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, NULL,
                                    0, NULL, Key->PublicKey, &Size))
    {
        Result = HRESULT_FROM_LAST_ERROR(GetLastError());
        CryptMemFree(Key->PublicKey);
        Key->PublicKey = NULL;
    }

Cleanup:
    if (Acquired)
        CryptReleaseContext(Acquired, 0);
    if (Api && Opened)
        Api->FreeObject(Opened);
    if (Api && Provider)
        Api->FreeObject(Provider);
    return Result;
}

static
DWORD
PfxLinkCertAndKey(
    _In_ PCCERT_CONTEXT Context,
    _Inout_ PPFX_IMPORT_KEY Key,
    _In_ DWORD Flags)
{
    const CNG_API *Api;
    CERT_KEY_CONTEXT KeyContext;
    SECURITY_STATUS Status;
    DWORD Size = 0;
    DWORD Error;
    PWSTR Name;

    if (!(Flags & PKCS12_NO_PERSIST_KEY))
    {
        if (!CertSetCertificateContextProperty(Context, CERT_KEY_PROV_INFO_PROP_ID, 0, &Key->ProvInfo))
            return HRESULT_FROM_LAST_ERROR(GetLastError());
        return ERROR_SUCCESS;
    }

    if (Key->UseCapi)
    {
        /* The certificate takes its own reference on the ephemeral provider */
        if (!CryptContextAddRef(Key->CapiProvider, NULL, 0))
            return HRESULT_FROM_LAST_ERROR(GetLastError());

        KeyContext.cbSize = sizeof(KeyContext);
        KeyContext.hCryptProv = Key->CapiProvider;
        KeyContext.dwKeySpec = Key->ProvInfo.dwKeySpec;
        if (!CertSetCertificateContextProperty(Context, CERT_KEY_CONTEXT_PROP_ID, 0, &KeyContext))
        {
            Error = HRESULT_FROM_LAST_ERROR(GetLastError());
            CryptReleaseContext(Key->CapiProvider, 0);
            return Error;
        }
        return ERROR_SUCCESS;
    }

    /* An ephemeral CNG key moves to the first certificate that claims it */
    if (!Key->CngKey)
        return (DWORD)NTE_BAD_DATA;

    Api = CngGetApi();
    if (!Api)
        return HRESULT_FROM_LAST_ERROR(GetLastError());

    if (Flags & PKCS12_NAMED_NO_PERSIST_KEY)
    {
        Status = Api->GetProperty(Key->CngKey, PfxEphemeralNameProperty, NULL, 0, &Size, 0);
        if (Status != ERROR_SUCCESS)
            return Status;

        Name = CryptMemAlloc(Size);
        if (!Name)
            return (DWORD)E_OUTOFMEMORY;
        PfxReplaceString(&Key->ProvInfo.pwszContainerName, Name);

        Status = Api->GetProperty(Key->CngKey, PfxEphemeralNameProperty, (PBYTE)Name, Size, &Size, 0);
        if (Status != ERROR_SUCCESS)
            return Status;

        if (!CertSetCertificateContextProperty(Context, CERT_KEY_PROV_INFO_PROP_ID, 0, &Key->ProvInfo))
            return HRESULT_FROM_LAST_ERROR(GetLastError());
    }

    if (!CertSetCertificateContextProperty(Context, CERT_NCRYPT_KEY_HANDLE_PROP_ID, 0, (const void *)Key->CngKey))
    {
        Error = HRESULT_FROM_LAST_ERROR(GetLastError());
        Api->FreeObject(Key->CngKey);
        Key->CngKey = 0;
        return Error;
    }

    Key->CngKey = 0;
    return ERROR_SUCCESS;
}

/* Removes the containers of keys persisted by a failed import. */
static
VOID
PfxDeletePersistedKey(
    _In_ const PFX_IMPORT_KEY *Key,
    _In_ DWORD Flags)
{
    const CNG_API *Api;
    NCRYPT_PROV_HANDLE Provider;
    NCRYPT_KEY_HANDLE Handle;
    HCRYPTPROV Scratch;
    DWORD Silent = Flags & PKCS12_IMPORT_SILENT;

    if (!Key->Persisted)
        return;

    if (Key->UseCapi)
    {
        CryptAcquireContextW(&Scratch, Key->ProvInfo.pwszContainerName, Key->ProvInfo.pwszProvName,
                             Key->ProvInfo.dwProvType, Key->ProvInfo.dwFlags | CRYPT_DELETEKEYSET | Silent);
        return;
    }

    Api = CngGetApi();
    if (!Api)
        return;

    Provider = 0;
    if (Api->OpenStorageProvider(&Provider, Key->ProvInfo.pwszProvName, Silent ? NCRYPT_SILENT_FLAG : 0) !=
        ERROR_SUCCESS)
    {
        return;
    }

    Handle = 0;
    if (Api->OpenKey(Provider, &Handle, Key->ProvInfo.pwszContainerName, Key->ProvInfo.dwKeySpec,
                     Key->ProvInfo.dwFlags | NCRYPT_SILENT_FLAG) == ERROR_SUCCESS)
    {
        Api->DeleteKey(Handle, Silent ? NCRYPT_SILENT_FLAG : 0);
    }
    Api->FreeObject(Provider);
}

static
VOID
PfxFreeImportKey(
    _Inout_ PPFX_IMPORT_KEY Key)
{
    const CNG_API *Api;

    if (Key->CapiProvider)
        CryptReleaseContext(Key->CapiProvider, 0);
    if (Key->CngKey)
    {
        Api = CngGetApi();
        if (Api)
            Api->FreeObject(Key->CngKey);
    }
    CryptMemFree(Key->ProvInfo.pwszContainerName);
    CryptMemFree(Key->ProvInfo.pwszProvName);
    CryptMemFree(Key->PublicKey);
    ZeroMemory(Key, sizeof(*Key));
}

static
BOOL
PfxSameKeyId(
    _In_ const CRYPT_DATA_BLOB *First,
    _In_ const CRYPT_DATA_BLOB *Second)
{
    return First->pbData && Second->pbData && First->cbData == Second->cbData &&
           !memcmp(First->pbData, Second->pbData, First->cbData);
}

/* Puts parsed certificates and keys into the store and key containers. */
static
BOOL
PfxImportContents(
    _In_ HCERTSTORE Store,
    _In_ const PFX_CONTENTS *Contents,
    _In_ DWORD Flags)
{
    static WCHAR PlaceholderContainer[] = L"PfxContainer";
    static WCHAR PlaceholderProvider[] = L"PfxProvider";
    CRYPT_KEY_PROV_INFO Placeholder;
    PPFX_IMPORT_CERT Certs = NULL;
    PPFX_IMPORT_KEY Keys = NULL;
    const PFX_BAG_ATTRIBUTES *Attributes;
    BOOL SkipKeys = (Flags & (PKCS12_ONLY_CERTIFICATES | PKCS12_ONLY_NOT_ENCRYPTED_CERTIFICATES)) != 0;
    BOOL Fatal = FALSE;
    DWORD Status = ERROR_SUCCESS;
    ULONG CertCount = 0;
    ULONG KeyCount = 0;
    ULONG Index;
    ULONG Other;

    if (Contents->CertCount)
    {
        Certs = CryptMemAlloc(Contents->CertCount * sizeof(*Certs));
        if (!Certs)
        {
            Status = (DWORD)E_OUTOFMEMORY;
            goto Failed;
        }
        ZeroMemory(Certs, Contents->CertCount * sizeof(*Certs));
    }
    if (Contents->KeyCount && !SkipKeys)
    {
        Keys = CryptMemAlloc(Contents->KeyCount * sizeof(*Keys));
        if (!Keys)
        {
            Status = (DWORD)E_OUTOFMEMORY;
            goto Failed;
        }
        ZeroMemory(Keys, Contents->KeyCount * sizeof(*Keys));
    }

    for (Index = 0; Index < Contents->CertCount; Index++)
    {
        Certs[Index].Entry = &Contents->Certs[Index];
        if (!CertAddEncodedCertificateToStore(Store, X509_ASN_ENCODING, Contents->Certs[Index].Encoded.pbData,
                                              Contents->Certs[Index].Encoded.cbData, CERT_STORE_ADD_ALWAYS,
                                              &Certs[Index].Context))
        {
            Certs[Index].Context = NULL;
            Status = HRESULT_FROM_LAST_ERROR(GetLastError());
            goto Failed;
        }
        CertCount = Index + 1;

        if (!PfxAddFriendlyName(Certs[Index].Context, &Contents->Certs[Index].Attributes))
        {
            Status = HRESULT_FROM_LAST_ERROR(GetLastError());
            goto Failed;
        }
    }

    for (Index = 0; Keys && Index < Contents->KeyCount; Index++)
    {
        Attributes = &Contents->Keys[Index].Attributes;
        Keys[Index].Entry = &Contents->Keys[Index];
        KeyCount = Index + 1;

        if (!(Flags & PKCS12_NO_PERSIST_KEY) && Attributes->FriendlyName)
        {
            Keys[Index].ProvInfo.pwszContainerName = PfxDuplicateString(Attributes->FriendlyName);
            if (!Keys[Index].ProvInfo.pwszContainerName)
            {
                Status = (DWORD)E_OUTOFMEMORY;
                goto Failed;
            }
        }
        if (Attributes->ProviderName)
        {
            Keys[Index].ProvInfo.pwszProvName = PfxDuplicateString(Attributes->ProviderName);
            if (!Keys[Index].ProvInfo.pwszProvName)
            {
                Status = (DWORD)E_OUTOFMEMORY;
                goto Failed;
            }
        }
        if ((Attributes->MachineKeySet && !(Flags & (CRYPT_MACHINE_KEYSET | CRYPT_USER_KEYSET))) ||
            (Flags & CRYPT_MACHINE_KEYSET))
        {
            Keys[Index].ProvInfo.dwFlags = CRYPT_MACHINE_KEYSET;
        }

        Status = PfxImportKey(&Keys[Index], Flags, &Fatal);
        if (Fatal)
            goto Failed;
    }

    /* Pair certificates with keys: local key id first, then the public key */
    for (Index = 0; Index < CertCount; Index++)
    {
        if (Certs[Index].Entry->Attributes.LocalKeyId.pbData)
        {
            if (SkipKeys)
            {
                ZeroMemory(&Placeholder, sizeof(Placeholder));
                Placeholder.pwszContainerName = PlaceholderContainer;
                Placeholder.pwszProvName = PlaceholderProvider;
                CertSetCertificateContextProperty(Certs[Index].Context, CERT_KEY_PROV_INFO_PROP_ID, 0, &Placeholder);
                continue;
            }

            for (Other = 0; Other < KeyCount; Other++)
            {
                if (PfxSameKeyId(&Certs[Index].Entry->Attributes.LocalKeyId,
                                 &Keys[Other].Entry->Attributes.LocalKeyId))
                {
                    Status = PfxLinkCertAndKey(Certs[Index].Context, &Keys[Other], Flags);
                    if (Status != ERROR_SUCCESS)
                        goto Failed;
                    Certs[Index].Linked = TRUE;
                    break;
                }
            }
        }

        for (Other = 0; !Certs[Index].Linked && Other < KeyCount; Other++)
        {
            if (!Keys[Other].PublicKey && PfxGetKeyPublicInfo(&Keys[Other], Flags) != ERROR_SUCCESS)
                continue;

            if (Keys[Other].PublicKey &&
                CertComparePublicKeyInfo(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, Keys[Other].PublicKey,
                                         &Certs[Index].Context->pCertInfo->SubjectPublicKeyInfo))
            {
                Status = PfxLinkCertAndKey(Certs[Index].Context, &Keys[Other], Flags);
                if (Status != ERROR_SUCCESS)
                    goto Failed;
                Certs[Index].Linked = TRUE;
            }
        }
    }

    for (Index = 0; Index < CertCount; Index++)
        CertFreeCertificateContext(Certs[Index].Context);
    goto Cleanup;

Failed:
    /* Undo everything this import placed */
    for (Index = 0; Index < CertCount; Index++)
    {
        if (Certs[Index].Context)
            CertDeleteCertificateFromStore(Certs[Index].Context);
    }
    if (!(Flags & PKCS12_NO_PERSIST_KEY))
    {
        for (Index = 0; Index < KeyCount; Index++)
            PfxDeletePersistedKey(&Keys[Index], Flags);
    }

Cleanup:
    for (Index = 0; Index < KeyCount; Index++)
        PfxFreeImportKey(&Keys[Index]);
    CryptMemFree(Keys);
    CryptMemFree(Certs);

    if (Status != ERROR_SUCCESS)
    {
        SetLastError(Status);
        return FALSE;
    }
    return TRUE;
}

/* Certificates from unencrypted bags only, no password needed. */
static
BOOL
PfxImportPlainCertificates(
    _In_ HCERTSTORE Store,
    _In_ const CRYPT_DATA_BLOB *Pfx)
{
    PFX_CONTENTS Contents;
    PCCERT_CONTEXT Context;
    DWORD Status;
    ULONG Index;
    BOOL Ok;

    Status = Pkcs12Parse(Pfx, NULL, 0, PFX_PARSE_PLAIN_ONLY | PFX_PARSE_SKIP_KEYS, &Contents);
    if (Status != ERROR_SUCCESS)
    {
        SetLastError(Status);
        return FALSE;
    }

    Ok = (Contents.CertCount != 0);
    for (Index = 0; Ok && Index < Contents.CertCount; Index++)
    {
        if (!Store)
            continue;

        Ok = CertAddEncodedCertificateToStore(Store, X509_ASN_ENCODING, Contents.Certs[Index].Encoded.pbData,
                                              Contents.Certs[Index].Encoded.cbData, CERT_STORE_ADD_ALWAYS,
                                              &Context);
        if (Ok)
        {
            Ok = PfxAddFriendlyName(Context, &Contents.Certs[Index].Attributes);
            CertFreeCertificateContext(Context);
        }
    }

    if (!Contents.CertCount)
        SetLastError(CRYPT_E_NOT_FOUND);
    Pkcs12FreeContents(&Contents);
    return Ok;
}

/* Shared body of PFXImportCertStore and PFXVerifyPassword. */
static
BOOL
PfxImport(
    _In_opt_ const CRYPT_DATA_BLOB *Pfx,
    _In_opt_ PCWSTR Password,
    _In_ DWORD Flags,
    _Out_opt_ HCERTSTORE *Result)
{
    static const WCHAR EmptyPassword[] = L"";
    WCHAR ShortPassword[PFX_SHORT_PASSWORD_CHARS + 1];
    PFX_CONTENTS Contents;
    HCERTSTORE Store = NULL;
    PCWSTR Current;
    DWORD CurrentBytes;
    DWORD Status;
    BOOL VerifyOnly = (Flags & PFX_IMPORT_VERIFY_ONLY) != 0;
    BOOL Empty;
    BOOL Ok = FALSE;

    if (Result)
        *Result = NULL;

    if ((Flags & PFX_IMPORT_INVALID_FLAGS) ||
        ((Flags & PKCS12_NAMED_NO_PERSIST_KEY) &&
         (Flags & (PKCS12_NO_PERSIST_KEY | PKCS12_ALWAYS_CNG_KSP)) !=
         (PKCS12_NO_PERSIST_KEY | PKCS12_ALWAYS_CNG_KSP)) ||
        !Pfx)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!VerifyOnly)
    {
        Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_ENUM_ARCHIVED_FLAG, NULL);
        if (!Store)
            return FALSE;
    }

    if (Flags & (PKCS12_ONLY_CERTIFICATES | PKCS12_ONLY_NOT_ENCRYPTED_CERTIFICATES))
    {
        if (PfxImportPlainCertificates(Store, Pfx))
        {
            Ok = TRUE;
            goto Done;
        }
        if (Flags & PKCS12_ONLY_NOT_ENCRYPTED_CERTIFICATES)
            goto Done;
    }

    Empty = (!Password || !*Password);
    if (Empty)
    {
        Current = EmptyPassword;
        CurrentBytes = sizeof(WCHAR);
    }
    else
    {
        Current = Password;
        CurrentBytes = (lstrlenW(Password) + 1) * sizeof(WCHAR);
    }

    Status = Pkcs12Parse(Pfx, Current, CurrentBytes, 0, &Contents);
    if (Status != ERROR_SUCCESS && !Empty && CurrentBytes >= PFX_LONG_PASSWORD_BYTES)
    {
        /* Older exporters cut passwords at 32 characters */
        memcpy(ShortPassword, Password, PFX_SHORT_PASSWORD_CHARS * sizeof(WCHAR));
        ShortPassword[PFX_SHORT_PASSWORD_CHARS] = 0;
        Current = ShortPassword;
        CurrentBytes = PFX_SHORT_PASSWORD_CHARS * sizeof(WCHAR);
        Status = Pkcs12Parse(Pfx, Current, CurrentBytes, 0, &Contents);
    }

    for (;;)
    {
        if (Status != ERROR_SUCCESS)
        {
            /* An empty password is tried as L"" first and then as no password */
            if (Current != EmptyPassword)
                break;
            Current = NULL;
            CurrentBytes = 0;
            Status = Pkcs12Parse(Pfx, NULL, 0, 0, &Contents);
            continue;
        }

        if (VerifyOnly)
        {
            Pkcs12FreeContents(&Contents);
            Ok = TRUE;
            break;
        }

        Ok = PfxImportContents(Store, &Contents, Flags);
        Status = GetLastError();
        Pkcs12FreeContents(&Contents);
        if (Ok || Current != EmptyPassword)
        {
            if (!Ok)
                SetLastError(Status);
            break;
        }

        Current = NULL;
        CurrentBytes = 0;
        Status = Pkcs12Parse(Pfx, NULL, 0, 0, &Contents);
    }

    if (!Ok && Status != ERROR_SUCCESS)
        SetLastError(Status);

    SecureZeroMemory(ShortPassword, sizeof(ShortPassword));

Done:
    if (!Ok)
    {
        if (Store)
        {
            Status = GetLastError();
            CertCloseStore(Store, 0);
            SetLastError(Status);
        }
        return FALSE;
    }

    if (Result)
        *Result = Store;
    return TRUE;
}

HCERTSTORE
WINAPI
PFXImportCertStore(
    _In_ CRYPT_DATA_BLOB *pPFX,
    _In_opt_ LPCWSTR szPassword,
    _In_ DWORD dwFlags)
{
    HCERTSTORE Store;

    TRACE("(%p, %p, %08lx)\n", pPFX, szPassword, dwFlags);

    if (!PfxImport(pPFX, szPassword, dwFlags, &Store))
        return NULL;

    /* With the verify bit set there is no store, only a nonzero success value */
    if (dwFlags & PFX_IMPORT_VERIFY_ONLY)
        return (HCERTSTORE)(ULONG_PTR)TRUE;
    return Store;
}

BOOL
WINAPI
PFXVerifyPassword(
    _In_ CRYPT_DATA_BLOB *pPFX,
    _In_opt_ LPCWSTR szPassword,
    _In_ DWORD dwFlags)
{
    TRACE("(%p, %p, %08lx)\n", pPFX, szPassword, dwFlags);

    return PfxImport(pPFX, szPassword, PFX_IMPORT_VERIFY_ONLY, NULL);
}
