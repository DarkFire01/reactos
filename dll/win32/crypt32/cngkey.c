/*
 * PROJECT:     ReactOS crypt32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CNG (NCrypt) private key support for certificates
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
#define SECURITY_WIN32
#include <secext.h>

#include "wine/debug.h"
#include "wine/exception.h"
#include "crypt32_private.h"
#include "cngkey.h"

WINE_DEFAULT_DEBUG_CHANNEL(crypt);

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

/* Default validity of a self signed certificate, 365.25 days in 100ns units */
#define SELF_SIGN_VALIDITY      315576000000000ULL

#define MAX_DIGEST_SIZE         64

/* CryptExportPublicKeyInfoEx encoding flags honored by self signing */
#define SELF_SIGN_EXPORT_FLAGS  0x3C000000

/** Key context property record: the stored CERT_KEY_CONTEXT plus its set flags. */
typedef struct _KEY_CONTEXT_RECORD
{
    struct store_CERT_KEY_CONTEXT Context;
    DWORD Flags;
} KEY_CONTEXT_RECORD, *PKEY_CONTEXT_RECORD;

typedef struct _CNG_API_IMPORT
{
    PCSTR Name;
    SIZE_T Offset;
} CNG_API_IMPORT;

typedef struct _CNG_SIGN_ALGORITHM
{
    PCSTR Oid;
    LPCWSTR HashName;
    BOOL Ecdsa;
} CNG_SIGN_ALGORITHM;

typedef struct _CNG_CURVE
{
    ULONG PublicMagic;
    ULONG DhMagic;
    LPCWSTR Name;
    BYTE OidLength;
    BYTE Oid[10];
} CNG_CURVE;

static const CNG_API_IMPORT CngImports[] =
{
    { "NCryptOpenStorageProvider", FIELD_OFFSET(CNG_API, OpenStorageProvider) },
    { "NCryptOpenKey", FIELD_OFFSET(CNG_API, OpenKey) },
    { "NCryptFreeObject", FIELD_OFFSET(CNG_API, FreeObject) },
    { "NCryptFreeBuffer", FIELD_OFFSET(CNG_API, FreeBuffer) },
    { "NCryptIsKeyHandle", FIELD_OFFSET(CNG_API, IsKeyHandle) },
    { "NCryptTranslateHandle", FIELD_OFFSET(CNG_API, TranslateHandle) },
    { "NCryptSignHash", FIELD_OFFSET(CNG_API, SignHash) },
    { "NCryptExportKey", FIELD_OFFSET(CNG_API, ExportKey) },
    { "NCryptGetProperty", FIELD_OFFSET(CNG_API, GetProperty) },
    { "NCryptSetProperty", FIELD_OFFSET(CNG_API, SetProperty) },
    { "NCryptImportKey", FIELD_OFFSET(CNG_API, ImportKey) },
    { "NCryptFinalizeKey", FIELD_OFFSET(CNG_API, FinalizeKey) },
    { "NCryptDeleteKey", FIELD_OFFSET(CNG_API, DeleteKey) },
    { "NCryptEnumStorageProviders", FIELD_OFFSET(CNG_API, EnumStorageProviders) },
    { "NCryptEnumKeys", FIELD_OFFSET(CNG_API, EnumKeys) },
};

static const CNG_SIGN_ALGORITHM CngSignAlgorithms[] =
{
    { szOID_RSA_MD5RSA, BCRYPT_MD5_ALGORITHM, FALSE },
    { szOID_RSA_SHA1RSA, BCRYPT_SHA1_ALGORITHM, FALSE },
    { szOID_OIWSEC_md5RSA, BCRYPT_MD5_ALGORITHM, FALSE },
    { szOID_OIWSEC_sha1RSASign, BCRYPT_SHA1_ALGORITHM, FALSE },
    { szOID_RSA_SHA256RSA, BCRYPT_SHA256_ALGORITHM, FALSE },
    { szOID_RSA_SHA384RSA, BCRYPT_SHA384_ALGORITHM, FALSE },
    { szOID_RSA_SHA512RSA, BCRYPT_SHA512_ALGORITHM, FALSE },
    { szOID_ECDSA_SHA1, BCRYPT_SHA1_ALGORITHM, TRUE },
    { szOID_ECDSA_SHA256, BCRYPT_SHA256_ALGORITHM, TRUE },
    { szOID_ECDSA_SHA384, BCRYPT_SHA384_ALGORITHM, TRUE },
    { szOID_ECDSA_SHA512, BCRYPT_SHA512_ALGORITHM, TRUE },
};

static const CNG_CURVE CngCurves[] =
{
    { BCRYPT_ECDSA_PUBLIC_P256_MAGIC, BCRYPT_ECDH_PUBLIC_P256_MAGIC, L"nistP256",
      10, { 0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07 } },
    { BCRYPT_ECDSA_PUBLIC_P384_MAGIC, BCRYPT_ECDH_PUBLIC_P384_MAGIC, L"nistP384",
      7, { 0x06, 0x05, 0x2B, 0x81, 0x04, 0x00, 0x22 } },
    { BCRYPT_ECDSA_PUBLIC_P521_MAGIC, BCRYPT_ECDH_PUBLIC_P521_MAGIC, L"nistP521",
      7, { 0x06, 0x05, 0x2B, 0x81, 0x04, 0x00, 0x23 } },
};

static const BYTE DerNull[] = { 0x05, 0x00 };
static const WCHAR NcryptModuleName[] = L"ncrypt.dll";

static CRITICAL_SECTION CngLock;
static CNG_API CngApi;
static LONG CngApiReady;

VOID
CngKeyInitialize(VOID)
{
    InitializeCriticalSection(&CngLock);
}

VOID
CngKeyUninitialize(VOID)
{
    DeleteCriticalSection(&CngLock);
}

const CNG_API *
CngGetApi(VOID)
{
    CNG_API Table;
    HMODULE Module;
    FARPROC Proc;
    ULONG Index;

    if (CngApiReady)
        return &CngApi;

    Module = LoadLibraryW(NcryptModuleName);
    if (!Module)
        return NULL;

    for (Index = 0; Index < ARRAY_SIZE(CngImports); Index++)
    {
        Proc = GetProcAddress(Module, CngImports[Index].Name);
        if (!Proc)
        {
            WARN("%s missing from ncrypt\n", CngImports[Index].Name);
            FreeLibrary(Module);
            SetLastError(ERROR_PROC_NOT_FOUND);
            return NULL;
        }
        *(FARPROC *)((PBYTE)&Table + CngImports[Index].Offset) = Proc;
    }

    /* The module reference stays for the life of the process */
    EnterCriticalSection(&CngLock);
    if (!CngApiReady)
    {
        CngApi = Table;
        InterlockedExchange(&CngApiReady, TRUE);
    }
    else
    {
        FreeLibrary(Module);
    }
    LeaveCriticalSection(&CngLock);
    return &CngApi;
}

BOOL
CngIsKeyHandle(
    _In_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Handle)
{
    const CNG_API *Api;
    DWORD Error;
    BOOL Result = FALSE;

    if (!Handle)
        return FALSE;

    /* An NCrypt handle cannot exist unless ncrypt is already loaded */
    Error = GetLastError();
    if (GetModuleHandleW(NcryptModuleName))
    {
        Api = CngGetApi();
        if (Api)
        {
            __TRY
            {
                Result = Api->IsKeyHandle(Handle);
            }
            __EXCEPT_PAGE_FAULT
            {
                Result = FALSE;
            }
            __ENDTRY
        }
    }
    SetLastError(Error);
    return Result;
}

static
VOID
CngFreeHandle(
    _In_ ULONG_PTR Handle)
{
    const CNG_API *Api;
    DWORD Error;

    if (!Handle)
        return;

    Error = GetLastError();
    Api = CngGetApi();
    if (Api)
        Api->FreeObject(Handle);
    SetLastError(Error);
}

/* Releases a CAPI or NCrypt handle depending on the key spec it travels with. */
static
VOID
ReleaseKeyHandle(
    _In_ ULONG_PTR Handle,
    _In_ DWORD KeySpec)
{
    DWORD Error;

    if (!Handle)
        return;

    if (KeySpec == CERT_NCRYPT_KEY_SPEC)
    {
        CngFreeHandle(Handle);
        return;
    }

    Error = GetLastError();
    CryptReleaseContext(Handle, 0);
    SetLastError(Error);
}

static
VOID
ReverseBytes(
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size)
{
    DWORD Low = 0;
    DWORD High = Size;
    BYTE Swap;

    while (High > Low + 1)
    {
        High -= 1;
        Swap = Data[Low];
        Data[Low] = Data[High];
        Data[High] = Swap;
        Low += 1;
    }
}

static
BOOL
CopyPropertyValue(
    _Out_writes_bytes_to_opt_(*Size, *Size) void *Data,
    _Inout_ DWORD *Size,
    _In_reads_bytes_(ValueSize) const void *Value,
    _In_ DWORD ValueSize)
{
    DWORD Available = Data ? *Size : 0;

    *Size = ValueSize;
    if (Available >= ValueSize)
    {
        memcpy(Data, Value, ValueSize);
        return TRUE;
    }
    if (Data)
    {
        SetLastError(ERROR_MORE_DATA);
        return FALSE;
    }
    return TRUE;
}

static
PCRYPT_KEY_PROV_INFO
GetKeyProvInfo(
    _In_ PCCERT_CONTEXT Cert)
{
    PCRYPT_KEY_PROV_INFO Info;
    DWORD Size = 0;

    if (!CertGetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, NULL, &Size))
        return NULL;

    Info = CryptMemAlloc(Size);
    if (!Info)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }

    if (!CertGetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, Info, &Size))
    {
        CryptMemFree(Info);
        return NULL;
    }
    return Info;
}

/* Key context property storage */

static
BOOL
KeyContextLookup(
    _In_ CONTEXT_PROPERTY_LIST *Properties,
    _Out_ PKEY_CONTEXT_RECORD Record)
{
    CRYPT_DATA_BLOB Blob;

    ZeroMemory(Record, sizeof(*Record));
    if (!Properties || !ContextPropertyList_FindProperty(Properties, CERT_KEY_CONTEXT_PROP_ID, &Blob))
        return FALSE;

    memcpy(Record, Blob.pbData, min(Blob.cbData, sizeof(*Record)));
    return TRUE;
}

static
VOID
KeyContextRelease(
    _In_ const KEY_CONTEXT_RECORD *Record)
{
    if (Record->Flags & CERT_STORE_NO_CRYPT_RELEASE_FLAG)
        return;

    ReleaseKeyHandle((ULONG_PTR)Record->Context.hCryptProv, Record->Context.dwKeySpec);
}

static
VOID
KeyContextRemove(
    _In_ CONTEXT_PROPERTY_LIST *Properties,
    _In_ BOOL Release)
{
    KEY_CONTEXT_RECORD Record;

    if (!KeyContextLookup(Properties, &Record))
        return;

    ContextPropertyList_RemoveProperty(Properties, CERT_KEY_CONTEXT_PROP_ID);
    if (Release)
        KeyContextRelease(&Record);
}

static
BOOL
KeyContextStore(
    _In_ CONTEXT_PROPERTY_LIST *Properties,
    _In_ ULONG_PTR Handle,
    _In_ DWORD KeySpec,
    _In_ DWORD Flags)
{
    KEY_CONTEXT_RECORD Record;

    KeyContextRemove(Properties, TRUE);

    ZeroMemory(&Record, sizeof(Record));
    Record.Context.cbSize = sizeof(Record.Context);
    Record.Context.hCryptProv = Handle;
    Record.Context.dwKeySpec = KeySpec;
    Record.Flags = Flags;
    return ContextPropertyList_SetProperty(Properties, CERT_KEY_CONTEXT_PROP_ID,
                                           (const BYTE *)&Record, sizeof(Record));
}

/* A cached handle is usable when its kind is allowed by the acquire flags. */
static
BOOL
KeyContextUsable(
    _In_ CONTEXT_PROPERTY_LIST *Properties,
    _In_ DWORD Flags,
    _Out_ PKEY_CONTEXT_RECORD Record)
{
    if (!KeyContextLookup(Properties, Record) || !Record->Context.hCryptProv)
        return FALSE;

    if (Record->Context.dwKeySpec == CERT_NCRYPT_KEY_SPEC)
        return (Flags & CRYPT_ACQUIRE_NCRYPT_KEY_FLAGS_MASK) != 0;

    return !(Flags & CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG);
}

BOOL
CertIsKeyHandlePropId(
    _In_ DWORD PropId)
{
    switch (PropId)
    {
        case CERT_KEY_PROV_HANDLE_PROP_ID:
        case CERT_KEY_CONTEXT_PROP_ID:
        case CERT_KEY_SPEC_PROP_ID:
        case CERT_NCRYPT_KEY_HANDLE_PROP_ID:
        case CERT_HCRYPTPROV_OR_NCRYPT_KEY_HANDLE_PROP_ID:
        case CERT_NCRYPT_KEY_HANDLE_TRANSFER_PROP_ID:
        case CERT_HCRYPTPROV_TRANSFER_PROP_ID:
            return TRUE;
    }
    return FALSE;
}

VOID
CertReleaseKeyContext(
    _In_ CONTEXT_PROPERTY_LIST *Properties)
{
    KEY_CONTEXT_RECORD Record;

    if (Properties && KeyContextLookup(Properties, &Record))
        KeyContextRelease(&Record);
}

BOOL
CertGetKeyHandleProperty(
    _In_ PCCERT_CONTEXT Cert,
    _In_ DWORD PropId,
    _Out_writes_bytes_to_opt_(*Size, *Size) void *Data,
    _Inout_ DWORD *Size)
{
    CONTEXT_PROPERTY_LIST *Properties = cert_from_ptr(Cert)->base.properties;
    PCRYPT_KEY_PROV_INFO Info;
    KEY_CONTEXT_RECORD Record;
    DWORD KeySpec;
    BOOL Found;
    BOOL Ok;

    /* Transfer ids hand the handle to the caller and drop it unreleased */
    EnterCriticalSection(&CngLock);
    Found = KeyContextLookup(Properties, &Record);
    if (Found && (PropId == CERT_NCRYPT_KEY_HANDLE_TRANSFER_PROP_ID || PropId == CERT_HCRYPTPROV_TRANSFER_PROP_ID))
        KeyContextRemove(Properties, FALSE);
    LeaveCriticalSection(&CngLock);

    if (PropId == CERT_NCRYPT_KEY_HANDLE_TRANSFER_PROP_ID)
        PropId = CERT_NCRYPT_KEY_HANDLE_PROP_ID;
    else if (PropId == CERT_HCRYPTPROV_TRANSFER_PROP_ID)
        PropId = CERT_KEY_PROV_HANDLE_PROP_ID;

    if (PropId == CERT_KEY_SPEC_PROP_ID)
    {
        if (Found)
        {
            KeySpec = Record.Context.dwKeySpec;
        }
        else
        {
            Info = GetKeyProvInfo(Cert);
            if (!Info)
                return FALSE;
            KeySpec = Info->dwKeySpec;
            CryptMemFree(Info);
        }
        return CopyPropertyValue(Data, Size, &KeySpec, sizeof(KeySpec));
    }

    *Size = 0;
    if (!Found)
    {
        SetLastError(CRYPT_E_NOT_FOUND);
        return FALSE;
    }

    Ok = TRUE;
    if (PropId == CERT_KEY_PROV_HANDLE_PROP_ID)
        Ok = (Record.Context.dwKeySpec != CERT_NCRYPT_KEY_SPEC);
    else if (PropId == CERT_NCRYPT_KEY_HANDLE_PROP_ID)
        Ok = (Record.Context.dwKeySpec == CERT_NCRYPT_KEY_SPEC);

    if (!Ok)
    {
        SetLastError(CRYPT_E_NOT_FOUND);
        return FALSE;
    }

    {
        ULONG_PTR Handle = (ULONG_PTR)Record.Context.hCryptProv;

        return CopyPropertyValue(Data, Size, &Handle, sizeof(Handle));
    }
}

BOOL
CertSetKeyHandleProperty(
    _In_ PCCERT_CONTEXT Cert,
    _In_ DWORD PropId,
    _In_ DWORD Flags,
    _In_opt_ const void *Data)
{
    CONTEXT_PROPERTY_LIST *Properties = cert_from_ptr(Cert)->base.properties;
    PCRYPT_KEY_PROV_INFO Info;
    const CERT_KEY_CONTEXT *KeyContext;
    KEY_CONTEXT_RECORD Record;
    DWORD KeySpec;
    BOOL Found;
    BOOL Ok;

    if (!Properties)
        return FALSE;

    if (PropId == CERT_HCRYPTPROV_OR_NCRYPT_KEY_HANDLE_PROP_ID)
    {
        if (Data && CngIsKeyHandle((ULONG_PTR)Data))
            PropId = CERT_NCRYPT_KEY_HANDLE_PROP_ID;
        else
            PropId = CERT_KEY_PROV_HANDLE_PROP_ID;
    }

    switch (PropId)
    {
        case CERT_NCRYPT_KEY_HANDLE_PROP_ID:
            EnterCriticalSection(&CngLock);
            if (Data)
            {
                Ok = KeyContextStore(Properties, (ULONG_PTR)Data, CERT_NCRYPT_KEY_SPEC, Flags);
            }
            else
            {
                KeyContextRemove(Properties, TRUE);
                Ok = TRUE;
            }
            LeaveCriticalSection(&CngLock);
            return Ok;

        case CERT_KEY_CONTEXT_PROP_ID:
            KeyContext = Data;
            if (KeyContext && KeyContext->cbSize != sizeof(*KeyContext))
            {
                SetLastError(E_INVALIDARG);
                return FALSE;
            }

            EnterCriticalSection(&CngLock);
            if (KeyContext)
            {
                Ok = KeyContextStore(Properties, KeyContext->hCryptProv, KeyContext->dwKeySpec, Flags);
            }
            else
            {
                KeyContextRemove(Properties, TRUE);
                Ok = TRUE;
            }
            LeaveCriticalSection(&CngLock);
            return Ok;

        case CERT_KEY_PROV_HANDLE_PROP_ID:
        case CERT_KEY_SPEC_PROP_ID:
            break;

        default:
            SetLastError(E_INVALIDARG);
            return FALSE;
    }

    EnterCriticalSection(&CngLock);
    Found = KeyContextLookup(Properties, &Record);

    if (Found && Record.Context.dwKeySpec == CERT_NCRYPT_KEY_SPEC)
    {
        if (PropId == CERT_KEY_SPEC_PROP_ID)
        {
            /* An NCrypt context only accepts its own spec */
            Ok = (Data && *(const DWORD *)Data == CERT_NCRYPT_KEY_SPEC);
            LeaveCriticalSection(&CngLock);
            if (!Ok)
                SetLastError(CRYPT_E_EXISTS);
            return Ok;
        }
        Found = FALSE;
    }

    if (Found)
    {
        if (PropId == CERT_KEY_SPEC_PROP_ID)
        {
            /* Keep the handle and its original flags, change only the spec */
            KeySpec = Data ? *(const DWORD *)Data : 0;
            ContextPropertyList_RemoveProperty(Properties, CERT_KEY_CONTEXT_PROP_ID);
            Ok = KeyContextStore(Properties, (ULONG_PTR)Record.Context.hCryptProv, KeySpec, Record.Flags);
        }
        else
        {
            Ok = KeyContextStore(Properties, (ULONG_PTR)Data, Record.Context.dwKeySpec, Flags);
        }
        LeaveCriticalSection(&CngLock);
        return Ok;
    }

    if (!Data)
    {
        KeyContextRemove(Properties, TRUE);
        LeaveCriticalSection(&CngLock);
        return TRUE;
    }

    if (PropId == CERT_KEY_SPEC_PROP_ID)
    {
        Ok = KeyContextStore(Properties, 0, *(const DWORD *)Data, Flags);
        LeaveCriticalSection(&CngLock);
        return Ok;
    }
    LeaveCriticalSection(&CngLock);

    /* A new provider handle takes its spec from the key provider info */
    KeySpec = 0;
    Info = GetKeyProvInfo(Cert);
    if (Info)
    {
        KeySpec = Info->dwKeySpec;
        CryptMemFree(Info);
    }

    EnterCriticalSection(&CngLock);
    Ok = KeyContextStore(Properties, (ULONG_PTR)Data, KeySpec, Flags);
    LeaveCriticalSection(&CngLock);
    return Ok;
}

/* Public key comparison */

BOOL
CngCompareCertAndKey(
    _In_ PCCERT_CONTEXT Cert,
    _In_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Key,
    _In_ DWORD KeySpec)
{
    PCERT_PUBLIC_KEY_INFO PublicKey;
    LPSTR Oid = NULL;
    DWORD Size = 0;
    BOOL Match = FALSE;

    if (Key && CngIsKeyHandle(Key))
        Oid = Cert->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId;

    if (!CryptExportPublicKeyInfoEx(Key, KeySpec, Cert->dwCertEncodingType, Oid, 0, NULL, NULL, &Size))
        return FALSE;

    PublicKey = CryptMemAlloc(Size);
    if (!PublicKey)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }

    if (CryptExportPublicKeyInfoEx(Key, KeySpec, Cert->dwCertEncodingType, Oid, 0, NULL, PublicKey, &Size))
    {
        Match = CertComparePublicKeyInfo(Cert->dwCertEncodingType, &Cert->pCertInfo->SubjectPublicKeyInfo,
                                         PublicKey);
        if (!Match)
            SetLastError(NTE_BAD_PUBLIC_KEY);
    }

    CryptMemFree(PublicKey);
    return Match;
}

/* Key acquisition */

static
BOOL
ProviderNameMatches(
    _In_opt_ LPCWSTR Name,
    _In_ LPCWSTR Expected)
{
    if (!Name || !*Name)
        return TRUE;

    return CompareStringW(MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT),
                          NORM_IGNORECASE, Name, -1, Expected, -1) == CSTR_EQUAL;
}

static
BOOL
AcquireCapiKey(
    _In_ DWORD Flags,
    _In_ const CRYPT_KEY_PROV_INFO *Info,
    _In_opt_ HWND Window,
    _Inout_ PCERT_KEY_CONTEXT KeyContext)
{
    LPCWSTR Upgrade = NULL;
    DWORD AcquireFlags;
    DWORD Index;
    BOOL Ok = FALSE;

    AcquireFlags = Info->dwFlags & ~CERT_SET_KEY_CONTEXT_PROP_ID;
    if (Flags & CRYPT_ACQUIRE_SILENT_FLAG)
        AcquireFlags |= CRYPT_SILENT;

    KeyContext->hCryptProv = 0;
    KeyContext->dwKeySpec = Info->dwKeySpec;

    if (Window && !CryptSetProvParam(0, PP_CLIENT_HWND, (const BYTE *)&Window, 0))
        return FALSE;

    /* Base providers are opened through their enhanced counterparts first */
    if (Info->dwProvType == PROV_RSA_FULL && ProviderNameMatches(Info->pwszProvName, MS_DEF_PROV_W))
        Upgrade = MS_ENHANCED_PROV_W;
    else if (Info->dwProvType == PROV_DSS_DH && ProviderNameMatches(Info->pwszProvName, MS_DEF_DSS_DH_PROV_W))
        Upgrade = MS_ENH_DSS_DH_PROV_W;

    if (Upgrade)
    {
        Ok = CryptAcquireContextW(&KeyContext->hCryptProv, Info->pwszContainerName, Upgrade,
                                  Info->dwProvType, AcquireFlags);
    }
    if (!Ok)
    {
        Ok = CryptAcquireContextW(&KeyContext->hCryptProv, Info->pwszContainerName, Info->pwszProvName,
                                  Info->dwProvType, AcquireFlags);
    }
    if (!Ok)
    {
        KeyContext->hCryptProv = 0;
        return FALSE;
    }

    for (Index = 0; Index < Info->cProvParam; Index++)
    {
        if (!CryptSetProvParam(KeyContext->hCryptProv, Info->rgProvParam[Index].dwParam,
                               Info->rgProvParam[Index].pbData, Info->rgProvParam[Index].dwFlags))
        {
            ReleaseKeyHandle(KeyContext->hCryptProv, KeyContext->dwKeySpec);
            KeyContext->hCryptProv = 0;
            return FALSE;
        }
    }
    return TRUE;
}

static
BOOL
GetSamCompatibleName(
    _Out_writes_(*Length) PWSTR Buffer,
    _Inout_ ULONG *Length)
{
    typedef BOOLEAN (WINAPI *GET_USER_NAME_EX_W)(EXTENDED_NAME_FORMAT, LPWSTR, PULONG);
    GET_USER_NAME_EX_W GetName;
    HMODULE Module;
    BOOL Ok = FALSE;

    Module = LoadLibraryW(L"secur32.dll");
    if (!Module)
        return FALSE;

    GetName = (GET_USER_NAME_EX_W)GetProcAddress(Module, "GetUserNameExW");
    if (GetName)
        Ok = GetName(NameSamCompatible, Buffer, Length);
    else
        SetLastError(ERROR_PROC_NOT_FOUND);

    FreeLibrary(Module);
    return Ok;
}

static
BOOL
AcquireCngKey(
    _In_ DWORD Flags,
    _In_ const CRYPT_KEY_PROV_INFO *Info,
    _In_opt_ HWND Window,
    _Inout_ PCERT_KEY_CONTEXT KeyContext)
{
    const CNG_API *Api;
    NCRYPT_PROV_HANDLE Provider = 0;
    NCRYPT_KEY_HANDLE Key = 0;
    SECURITY_STATUS Status;
    SECURITY_STATUS ProviderWindow = ERROR_SUCCESS;
    SECURITY_STATUS KeyWindow = ERROR_SUCCESS;
    LPCWSTR ProviderName = Info->pwszProvName;
    LPCWSTR KeyName = Info->pwszContainerName;
    PWSTR DefaultName = NULL;
    WCHAR UserName[257];
    ULONG Length;
    DWORD OpenFlags;
    DWORD Size;
    BOOL Ok = FALSE;

    KeyContext->hCryptProv = 0;
    KeyContext->dwKeySpec = CERT_NCRYPT_KEY_SPEC;

    Api = CngGetApi();
    if (!Api)
        return FALSE;

    OpenFlags = Info->dwFlags & NCRYPT_MACHINE_KEY_FLAG;
    if ((Flags | Info->dwFlags) & CRYPT_ACQUIRE_SILENT_FLAG)
        OpenFlags |= NCRYPT_SILENT_FLAG;

    if (!ProviderName || !*ProviderName)
    {
        Size = 0;
        if (!CryptGetDefaultProviderW(Info->dwProvType, NULL, CRYPT_MACHINE_DEFAULT, NULL, &Size) ||
            Size < sizeof(WCHAR))
        {
            goto Cleanup;
        }

        DefaultName = CryptMemAlloc(Size + sizeof(WCHAR));
        if (!DefaultName)
        {
            SetLastError(ERROR_OUTOFMEMORY);
            goto Cleanup;
        }
        if (!CryptGetDefaultProviderW(Info->dwProvType, NULL, CRYPT_MACHINE_DEFAULT, DefaultName, &Size))
            goto Cleanup;
        ProviderName = DefaultName;
    }

    if (!KeyName || !*KeyName)
    {
        if (!(Info->dwFlags & CRYPT_MACHINE_KEYSET) || Info->dwProvType == PROV_DSS ||
            Info->dwProvType == PROV_DSS_DH || Info->dwProvType == PROV_DH_SCHANNEL)
        {
            Length = ARRAY_SIZE(UserName);
            if (!GetSamCompatibleName(UserName, &Length))
                goto Cleanup;
            KeyName = UserName;
        }
        else
        {
            KeyName = L"DefaultKeys";
        }
    }

    Status = Api->OpenStorageProvider(&Provider, ProviderName, 0);
    if (Status != ERROR_SUCCESS)
    {
        SetLastError(Status);
        goto Cleanup;
    }

    if (Window)
    {
        ProviderWindow = Api->SetProperty(Provider, NCRYPT_WINDOW_HANDLE_PROPERTY, (PBYTE)&Window,
                                          sizeof(Window), 0);
    }

    Status = Api->OpenKey(Provider, &Key, KeyName,
                          Info->dwKeySpec == CERT_NCRYPT_KEY_SPEC ? 0 : Info->dwKeySpec, OpenFlags);
    if (Status != ERROR_SUCCESS)
    {
        Key = 0;
        SetLastError(Status);
        goto Cleanup;
    }

    if (Window)
        KeyWindow = Api->SetProperty(Key, NCRYPT_WINDOW_HANDLE_PROPERTY, (PBYTE)&Window, sizeof(Window), 0);

    /* The window only has to reach one of the two objects */
    if (ProviderWindow != ERROR_SUCCESS && KeyWindow != ERROR_SUCCESS)
    {
        SetLastError(KeyWindow);
        goto Cleanup;
    }
    Ok = TRUE;

Cleanup:
    if (Provider)
        CngFreeHandle(Provider);
    if (DefaultName)
        CryptMemFree(DefaultName);
    KeyContext->hCryptProv = Key;
    return Ok;
}

static
BOOL
AcquireKeyContext(
    _In_ PCCERT_CONTEXT Cert,
    _In_ DWORD Flags,
    _In_ const CRYPT_KEY_PROV_INFO *Info,
    _In_opt_ HWND Window,
    _Inout_ PCERT_KEY_CONTEXT KeyContext,
    _Inout_ BOOL *Mismatch)
{
    BOOL Ok;

    if (!Info->dwProvType)
    {
        if (!(Flags & CRYPT_ACQUIRE_NCRYPT_KEY_FLAGS_MASK))
        {
            SetLastError(NTE_BAD_PROV_TYPE);
            return FALSE;
        }
        Flags = (Flags & ~(CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG | CRYPT_ACQUIRE_PREFER_NCRYPT_KEY_FLAG)) |
                CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG;
    }

    /* DSS keys are preferred from CAPI even when CNG is preferred */
    if ((Flags & CRYPT_ACQUIRE_PREFER_NCRYPT_KEY_FLAG) &&
        (Info->dwProvType == PROV_DSS || Info->dwProvType == PROV_DSS_DH))
    {
        Flags = (Flags & ~CRYPT_ACQUIRE_PREFER_NCRYPT_KEY_FLAG) | CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG;
    }

    if (Flags & (CRYPT_ACQUIRE_PREFER_NCRYPT_KEY_FLAG | CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG))
    {
        Ok = AcquireCngKey(Flags, Info, Window, KeyContext);
        if (!Ok && !(Flags & CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG) && GetLastError() != SCARD_W_CANCELLED_BY_USER)
        {
            ReleaseKeyHandle(KeyContext->hCryptProv, KeyContext->dwKeySpec);
            Ok = AcquireCapiKey(Flags, Info, Window, KeyContext);
        }
    }
    else
    {
        Ok = AcquireCapiKey(Flags, Info, Window, KeyContext);
        if (!Ok && (Flags & CRYPT_ACQUIRE_NCRYPT_KEY_FLAGS_MASK) && GetLastError() != SCARD_W_CANCELLED_BY_USER)
            Ok = AcquireCngKey(Flags, Info, Window, KeyContext);
    }

    if (Ok)
    {
        if (!(Flags & CRYPT_ACQUIRE_COMPARE_KEY_FLAG) ||
            CngCompareCertAndKey(Cert, KeyContext->hCryptProv, KeyContext->dwKeySpec))
        {
            return TRUE;
        }
        *Mismatch = TRUE;
        SetLastError(NTE_BAD_PUBLIC_KEY);
    }

    ReleaseKeyHandle(KeyContext->hCryptProv, KeyContext->dwKeySpec);
    KeyContext->hCryptProv = 0;
    return FALSE;
}

/* Recovers key provider info for a certificate that lost it; looks in the user's My store. */
static
PCRYPT_KEY_PROV_INFO
RecoverKeyProvInfo(
    _In_ PCCERT_CONTEXT Cert)
{
    PCRYPT_KEY_PROV_INFO Info = NULL;
    PCCERT_CONTEXT Match;
    HCERTSTORE Store;

    Store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                          CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG, L"My");
    if (!Store)
        return NULL;

    Match = CertFindCertificateInStore(Store, Cert->dwCertEncodingType, 0, CERT_FIND_EXISTING, Cert, NULL);
    if (Match)
    {
        Info = GetKeyProvInfo(Match);
        CertFreeCertificateContext(Match);
    }

    CertCloseStore(Store, 0);
    return Info;
}

BOOL
WINAPI
CryptAcquireCertificatePrivateKey(
    _In_ PCCERT_CONTEXT pCert,
    _In_ DWORD dwFlags,
    _In_opt_ void *pvParameters,
    _Out_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE *phCryptProvOrNCryptKey,
    _Out_opt_ DWORD *pdwKeySpec,
    _Out_opt_ BOOL *pfCallerFreeProvOrNCryptKey)
{
    CONTEXT_PROPERTY_LIST *Properties;
    PCRYPT_KEY_PROV_INFO Info = NULL;
    CERT_KEY_CONTEXT KeyContext;
    KEY_CONTEXT_RECORD Cached;
    HWND Window = NULL;
    DWORD Flags;
    DWORD Error;
    BOOL Recovered = FALSE;
    BOOL Mismatch = FALSE;
    BOOL CallerFree = FALSE;
    BOOL Ok = FALSE;

    TRACE("(%p, %08lx, %p, %p, %p, %p)\n", pCert, dwFlags, pvParameters, phCryptProvOrNCryptKey,
          pdwKeySpec, pfCallerFreeProvOrNCryptKey);

    ZeroMemory(&KeyContext, sizeof(KeyContext));

    if ((dwFlags & (CRYPT_ACQUIRE_SILENT_FLAG | CRYPT_ACQUIRE_WINDOW_HANDLE_FLAG)) ==
        (CRYPT_ACQUIRE_SILENT_FLAG | CRYPT_ACQUIRE_WINDOW_HANDLE_FLAG))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        goto Done;
    }

    if ((dwFlags & CRYPT_ACQUIRE_WINDOW_HANDLE_FLAG) && pvParameters)
        Window = *(HWND *)pvParameters;

    Flags = dwFlags & ~CRYPT_ACQUIRE_NO_HEALING;

    if (!pCert)
    {
        SetLastError(E_INVALIDARG);
        goto Done;
    }
    Properties = cert_from_ptr(pCert)->base.properties;

    if (Flags & (CRYPT_ACQUIRE_CACHE_FLAG | CRYPT_ACQUIRE_USE_PROV_INFO_FLAG))
    {
        EnterCriticalSection(&CngLock);
        Ok = KeyContextUsable(Properties, Flags, &Cached);
        LeaveCriticalSection(&CngLock);

        if (Ok)
        {
            *phCryptProvOrNCryptKey = (HCRYPTPROV_OR_NCRYPT_KEY_HANDLE)Cached.Context.hCryptProv;
            if (pdwKeySpec)
                *pdwKeySpec = Cached.Context.dwKeySpec;
            if (pfCallerFreeProvOrNCryptKey)
                *pfCallerFreeProvOrNCryptKey = FALSE;
            return TRUE;
        }
    }

    Info = GetKeyProvInfo(pCert);
    if (!Info)
    {
        if (dwFlags & CRYPT_ACQUIRE_NO_HEALING)
            goto Done;

        Recovered = TRUE;
        Info = RecoverKeyProvInfo(pCert);
        if (!Info)
        {
            SetLastError(CRYPT_E_NO_KEY_PROPERTY);
            goto Done;
        }
        if (!CertSetCertificateContextProperty(pCert, CERT_KEY_PROV_INFO_PROP_ID, 0, Info))
            goto Done;
    }

    if (!AcquireKeyContext(pCert, Flags, Info, Window, &KeyContext, &Mismatch))
    {
        Error = GetLastError();
        if ((dwFlags & CRYPT_ACQUIRE_NO_HEALING) || Recovered || Error == ERROR_CANCELLED ||
            Error == SCARD_W_CANCELLED_BY_USER || Error == (DWORD)HRESULT_FROM_WIN32(ERROR_CANCELLED) ||
            Error == NTE_BAD_PROV_TYPE)
        {
            goto Failed;
        }

        CryptMemFree(Info);
        Info = RecoverKeyProvInfo(pCert);
        if (!Info)
        {
            SetLastError(Error);
            goto Failed;
        }
        if (!AcquireKeyContext(pCert, Flags, Info, Window, &KeyContext, &Mismatch) ||
            !CertSetCertificateContextProperty(pCert, CERT_KEY_PROV_INFO_PROP_ID, 0, Info))
        {
            goto Failed;
        }
    }

    if ((Flags & CRYPT_ACQUIRE_CACHE_FLAG) ||
        ((Flags & CRYPT_ACQUIRE_USE_PROV_INFO_FLAG) && (Info->dwFlags & CERT_SET_KEY_CONTEXT_PROP_ID)))
    {
        EnterCriticalSection(&CngLock);
        if (KeyContextUsable(Properties, Flags, &Cached) && Cached.Context.dwKeySpec == KeyContext.dwKeySpec)
        {
            /* Someone cached an equivalent handle meanwhile; hand that one out */
            ReleaseKeyHandle(KeyContext.hCryptProv, KeyContext.dwKeySpec);
            KeyContext.hCryptProv = (HCRYPTPROV)Cached.Context.hCryptProv;
            Ok = TRUE;
        }
        else
        {
            Ok = KeyContextStore(Properties, KeyContext.hCryptProv, KeyContext.dwKeySpec, 0);
        }
        LeaveCriticalSection(&CngLock);

        if (!Ok)
            goto Failed;
        CallerFree = FALSE;
    }
    else
    {
        CallerFree = TRUE;
    }

    Ok = TRUE;
    goto Done;

Failed:
    if (Mismatch)
        SetLastError(NTE_BAD_PUBLIC_KEY);
    ReleaseKeyHandle(KeyContext.hCryptProv, KeyContext.dwKeySpec);
    KeyContext.hCryptProv = 0;
    Ok = FALSE;

Done:
    if (Info)
        CryptMemFree(Info);
    *phCryptProvOrNCryptKey = KeyContext.hCryptProv;
    if (pdwKeySpec)
        *pdwKeySpec = KeyContext.dwKeySpec;
    if (pfCallerFreeProvOrNCryptKey)
        *pfCallerFreeProvOrNCryptKey = Ok ? CallerFree : FALSE;
    return Ok;
}

BOOL
CngKeyProvInfoMatchesCert(
    _In_ PCCERT_CONTEXT Cert,
    _In_ const CRYPT_KEY_PROV_INFO *Info)
{
    CERT_KEY_CONTEXT KeyContext;
    BOOL Match = FALSE;

    ZeroMemory(&KeyContext, sizeof(KeyContext));
    if (AcquireCngKey(CRYPT_ACQUIRE_SILENT_FLAG, Info, NULL, &KeyContext))
        Match = CngCompareCertAndKey(Cert, KeyContext.hCryptProv, KeyContext.dwKeySpec);

    ReleaseKeyHandle(KeyContext.hCryptProv, KeyContext.dwKeySpec);
    return Match;
}

/* Signing */

static
const CNG_SIGN_ALGORITHM *
FindSignAlgorithm(
    _In_opt_ PCSTR Oid)
{
    ULONG Index;

    if (!Oid)
        return NULL;

    for (Index = 0; Index < ARRAY_SIZE(CngSignAlgorithms); Index++)
    {
        if (!strcmp(CngSignAlgorithms[Index].Oid, Oid))
            return &CngSignAlgorithms[Index];
    }
    return NULL;
}

static
BOOL
HashBuffer(
    _In_ LPCWSTR HashName,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ DWORD Size,
    _Out_writes_bytes_(MAX_DIGEST_SIZE) PBYTE Digest,
    _Out_ DWORD *DigestSize)
{
    BCRYPT_ALG_HANDLE Algorithm;
    BCRYPT_HASH_HANDLE Hash = NULL;
    NTSTATUS Status;
    ULONG Got;

    *DigestSize = 0;
    Status = BCryptOpenAlgorithmProvider(&Algorithm, HashName, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    Status = BCryptGetProperty(Algorithm, BCRYPT_HASH_LENGTH, (PUCHAR)DigestSize, sizeof(*DigestSize), &Got, 0);
    if (NT_SUCCESS(Status) && *DigestSize > MAX_DIGEST_SIZE)
        Status = STATUS_BUFFER_TOO_SMALL;
    if (NT_SUCCESS(Status))
        Status = BCryptCreateHash(Algorithm, &Hash, NULL, 0, NULL, 0, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptHashData(Hash, (PUCHAR)Data, Size, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptFinishHash(Hash, Digest, *DigestSize, 0);

    if (Hash)
        BCryptDestroyHash(Hash);
    BCryptCloseAlgorithmProvider(Algorithm, 0);

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}

static
DWORD
DerLengthSize(
    _In_ DWORD Length)
{
    if (Length < 0x80)
        return 1;
    if (Length < 0x100)
        return 2;
    if (Length < 0x10000)
        return 3;
    return 4;
}

static
PBYTE
DerPutHeader(
    _Out_ PBYTE Out,
    _In_ BYTE Tag,
    _In_ DWORD Length)
{
    DWORD Count = DerLengthSize(Length) - 1;

    *Out++ = Tag;
    if (!Count)
    {
        *Out++ = (BYTE)Length;
        return Out;
    }

    *Out++ = (BYTE)(0x80 | Count);
    while (Count)
    {
        Count -= 1;
        *Out++ = (BYTE)(Length >> (8 * Count));
    }
    return Out;
}

/* Content size of an unsigned big endian INTEGER, minimal form. */
static
DWORD
DerUnsignedSize(
    _In_reads_bytes_(Size) const BYTE *Value,
    _In_ DWORD Size)
{
    while (Size > 1 && !*Value)
    {
        Value++;
        Size -= 1;
    }
    return Size + ((*Value & 0x80) ? 1 : 0);
}

static
PBYTE
DerPutUnsigned(
    _Out_ PBYTE Out,
    _In_reads_bytes_(Size) const BYTE *Value,
    _In_ DWORD Size)
{
    DWORD Content = DerUnsignedSize(Value, Size);

    while (Size > 1 && !*Value)
    {
        Value++;
        Size -= 1;
    }

    Out = DerPutHeader(Out, 0x02, Content);
    if (Content > Size)
        *Out++ = 0;
    memcpy(Out, Value, Size);
    return Out + Size;
}

/* Signs with an NCrypt key; output is little endian as the X509_CERT encoder expects. */
static
BOOL
SignWithNcryptKey(
    _In_ NCRYPT_KEY_HANDLE Key,
    _In_ const CNG_SIGN_ALGORITHM *Algorithm,
    _In_reads_bytes_(ToBeSignedSize) const BYTE *ToBeSigned,
    _In_ DWORD ToBeSignedSize,
    _Out_writes_bytes_to_opt_(*SignatureSize, *SignatureSize) PBYTE Signature,
    _Inout_ DWORD *SignatureSize)
{
    const CNG_API *Api = CngGetApi();
    BCRYPT_PKCS1_PADDING_INFO Padding;
    BYTE Digest[MAX_DIGEST_SIZE];
    SECURITY_STATUS Status;
    DWORD DigestSize;
    DWORD Needed = 0;
    DWORD Half;
    DWORD Content;
    PBYTE Raw;
    PBYTE Out;

    if (!Api)
        return FALSE;

    if (!HashBuffer(Algorithm->HashName, ToBeSigned, ToBeSignedSize, Digest, &DigestSize))
        return FALSE;

    if (!Algorithm->Ecdsa)
    {
        Padding.pszAlgId = Algorithm->HashName;
        Status = Api->SignHash(Key, &Padding, Digest, DigestSize, NULL, 0, &Needed, NCRYPT_PAD_PKCS1_FLAG);
        if (Status != ERROR_SUCCESS)
        {
            SetLastError(Status);
            return FALSE;
        }

        if (!Signature)
        {
            *SignatureSize = Needed;
            return TRUE;
        }
        if (*SignatureSize < Needed)
        {
            *SignatureSize = Needed;
            SetLastError(ERROR_MORE_DATA);
            return FALSE;
        }

        Status = Api->SignHash(Key, &Padding, Digest, DigestSize, Signature, Needed, &Needed, NCRYPT_PAD_PKCS1_FLAG);
        if (Status != ERROR_SUCCESS)
        {
            SetLastError(Status);
            return FALSE;
        }

        *SignatureSize = Needed;
        ReverseBytes(Signature, Needed);
        return TRUE;
    }

    /* ECDSA gives r || s, which certificates carry as a DER sequence */
    Status = Api->SignHash(Key, NULL, Digest, DigestSize, NULL, 0, &Needed, 0);
    if (Status != ERROR_SUCCESS)
    {
        SetLastError(Status);
        return FALSE;
    }

    Half = Needed / 2;
    if (!Signature)
    {
        Content = 2 * (1 + DerLengthSize(Half + 1) + Half + 1);
        *SignatureSize = 1 + DerLengthSize(Content) + Content;
        return TRUE;
    }

    Raw = CryptMemAlloc(Needed);
    if (!Raw)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }

    Status = Api->SignHash(Key, NULL, Digest, DigestSize, Raw, Needed, &Needed, 0);
    if (Status != ERROR_SUCCESS)
    {
        CryptMemFree(Raw);
        SetLastError(Status);
        return FALSE;
    }

    Half = Needed / 2;
    Content = 1 + DerLengthSize(DerUnsignedSize(Raw, Half)) + DerUnsignedSize(Raw, Half) +
              1 + DerLengthSize(DerUnsignedSize(Raw + Half, Half)) + DerUnsignedSize(Raw + Half, Half);
    Needed = 1 + DerLengthSize(Content) + Content;

    if (*SignatureSize < Needed)
    {
        CryptMemFree(Raw);
        *SignatureSize = Needed;
        SetLastError(ERROR_MORE_DATA);
        return FALSE;
    }

    Out = DerPutHeader(Signature, 0x30, Content);
    Out = DerPutUnsigned(Out, Raw, Half);
    DerPutUnsigned(Out, Raw + Half, Half);
    CryptMemFree(Raw);

    *SignatureSize = Needed;
    ReverseBytes(Signature, Needed);
    return TRUE;
}

BOOL
CngSignCertificate(
    _In_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Key,
    _In_ DWORD KeySpec,
    _In_reads_bytes_(ToBeSignedSize) const BYTE *ToBeSigned,
    _In_ DWORD ToBeSignedSize,
    _In_ PCRYPT_ALGORITHM_IDENTIFIER SignatureAlgorithm,
    _Out_writes_bytes_to_opt_(*SignatureSize, *SignatureSize) PBYTE Signature,
    _Inout_ DWORD *SignatureSize,
    _Out_ BOOL *Handled)
{
    const CNG_SIGN_ALGORITHM *Algorithm;
    const CNG_API *Api;
    NCRYPT_KEY_HANDLE Translated = 0;
    SECURITY_STATUS Status;
    BOOL IsNcrypt;
    BOOL Ok;

    *Handled = FALSE;
    Algorithm = FindSignAlgorithm(SignatureAlgorithm->pszObjId);
    if (!Key || !Algorithm)
        return FALSE;

    /* ECDSA has no CAPI implementation; CAPI keys go through a translated handle */
    IsNcrypt = CngIsKeyHandle(Key);
    if (!IsNcrypt && !Algorithm->Ecdsa)
        return FALSE;

    *Handled = TRUE;
    if (IsNcrypt)
        return SignWithNcryptKey(Key, Algorithm, ToBeSigned, ToBeSignedSize, Signature, SignatureSize);

    Api = CngGetApi();
    if (!Api)
        return FALSE;

    Status = Api->TranslateHandle(NULL, &Translated, Key, 0, KeySpec, 0);
    if (Status != ERROR_SUCCESS)
    {
        SetLastError(Status);
        return FALSE;
    }

    Ok = SignWithNcryptKey(Translated, Algorithm, ToBeSigned, ToBeSignedSize, Signature, SignatureSize);
    CngFreeHandle(Translated);
    return Ok;
}

/* Public key export */

static
const CNG_CURVE *
FindCurve(
    _In_ ULONG Magic,
    _In_opt_ LPCWSTR CurveName)
{
    ULONG Index;

    for (Index = 0; Index < ARRAY_SIZE(CngCurves); Index++)
    {
        if (CngCurves[Index].PublicMagic == Magic || CngCurves[Index].DhMagic == Magic)
            return &CngCurves[Index];
        if (CurveName && !lstrcmpiW(CngCurves[Index].Name, CurveName))
            return &CngCurves[Index];
    }
    return NULL;
}

static
BOOL
ExportNcryptBlob(
    _In_ const CNG_API *Api,
    _In_ NCRYPT_KEY_HANDLE Key,
    _In_ LPCWSTR BlobType,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Blob,
    _Out_ DWORD *Size)
{
    SECURITY_STATUS Status;

    *Blob = NULL;
    *Size = 0;
    Status = Api->ExportKey(Key, 0, BlobType, NULL, NULL, 0, Size, 0);
    if (Status == ERROR_SUCCESS)
    {
        *Blob = CryptMemAlloc(*Size);
        if (!*Blob)
            Status = NTE_NO_MEMORY;
    }
    if (Status == ERROR_SUCCESS)
        Status = Api->ExportKey(Key, 0, BlobType, NULL, *Blob, *Size, Size, 0);

    if (Status != ERROR_SUCCESS)
    {
        CryptMemFree(*Blob);
        *Blob = NULL;
        SetLastError(Status);
        return FALSE;
    }
    return TRUE;
}

BOOL
CngExportPublicKeyInfo(
    _In_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Key,
    _In_ DWORD dwCertEncodingType,
    _In_opt_ LPSTR pszPublicKeyObjId,
    _In_ DWORD dwFlags,
    _Out_writes_bytes_to_opt_(*pcbInfo, *pcbInfo) PCERT_PUBLIC_KEY_INFO pInfo,
    _Inout_ DWORD *pcbInfo)
{
    const CNG_API *Api;
    const CNG_CURVE *Curve;
    const BCRYPT_ECCKEY_BLOB *EccHeader;
    WCHAR Group[NCRYPT_ALGORITHM_GROUP_PROPERTY_LENGTH];
    WCHAR CurveName[64];
    SECURITY_STATUS Status;
    LPCSTR Oid;
    const BYTE *Parameters;
    DWORD ParametersSize;
    PBYTE Blob = NULL;
    DWORD BlobSize;
    PBYTE Bits = NULL;
    DWORD BitsSize = 0;
    DWORD OidSize;
    DWORD Needed;
    DWORD Got;
    BOOL LocalBits = FALSE;
    BOOL Ok = FALSE;
    PBYTE Out;

    if ((dwFlags & (CRYPT_OID_USE_CURVE_NAME_FOR_ENCODE_FLAG | CRYPT_OID_USE_CURVE_PARAMETERS_FOR_ENCODE_FLAG)) ==
        (CRYPT_OID_USE_CURVE_NAME_FOR_ENCODE_FLAG | CRYPT_OID_USE_CURVE_PARAMETERS_FOR_ENCODE_FLAG))
    {
        SetLastError(E_INVALIDARG);
        return FALSE;
    }

    Api = CngGetApi();
    if (!Api)
        return FALSE;

    Status = Api->GetProperty(Key, NCRYPT_ALGORITHM_GROUP_PROPERTY, (PBYTE)Group, sizeof(Group), &Got, 0);
    if (Status != ERROR_SUCCESS)
    {
        SetLastError(Status);
        return FALSE;
    }

    if (!lstrcmpiW(Group, NCRYPT_RSA_ALGORITHM_GROUP))
    {
        if (!ExportNcryptBlob(Api, Key, BCRYPT_RSAPUBLIC_BLOB, &Blob, &BlobSize))
            return FALSE;

        if (!CryptEncodeObjectEx(dwCertEncodingType, CNG_RSA_PUBLIC_KEY_BLOB, Blob, CRYPT_ENCODE_ALLOC_FLAG,
                                 NULL, &Bits, &BitsSize))
        {
            goto Cleanup;
        }

        Oid = pszPublicKeyObjId ? pszPublicKeyObjId : szOID_RSA_RSA;
        Parameters = DerNull;
        ParametersSize = sizeof(DerNull);
    }
    else if (!lstrcmpiW(Group, NCRYPT_ECDSA_ALGORITHM_GROUP) || !lstrcmpiW(Group, NCRYPT_ECDH_ALGORITHM_GROUP))
    {
        if (!ExportNcryptBlob(Api, Key, BCRYPT_ECCPUBLIC_BLOB, &Blob, &BlobSize))
            return FALSE;

        EccHeader = (const BCRYPT_ECCKEY_BLOB *)Blob;
        if (BlobSize < sizeof(*EccHeader) || BlobSize < sizeof(*EccHeader) + 2 * EccHeader->cbKey)
        {
            SetLastError(NTE_BAD_DATA);
            goto Cleanup;
        }

        CurveName[0] = 0;
        Curve = FindCurve(EccHeader->dwMagic, NULL);
        if (!Curve &&
            Api->GetProperty(Key, NCRYPT_ECC_CURVE_NAME_PROPERTY, (PBYTE)CurveName, sizeof(CurveName), &Got, 0) ==
            ERROR_SUCCESS)
        {
            Curve = FindCurve(0, CurveName);
        }
        if (!Curve)
        {
            SetLastError(ERROR_NOT_SUPPORTED);
            goto Cleanup;
        }

        /* Uncompressed point: 04 || X || Y */
        BitsSize = 1 + 2 * EccHeader->cbKey;
        Bits = CryptMemAlloc(BitsSize);
        if (!Bits)
        {
            SetLastError(ERROR_OUTOFMEMORY);
            goto Cleanup;
        }
        LocalBits = TRUE;
        Bits[0] = 0x04;
        memcpy(Bits + 1, EccHeader + 1, 2 * EccHeader->cbKey);

        Oid = pszPublicKeyObjId ? pszPublicKeyObjId : szOID_ECC_PUBLIC_KEY;
        Parameters = Curve->Oid;
        ParametersSize = Curve->OidLength;
    }
    else
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        goto Cleanup;
    }

    OidSize = (DWORD)strlen(Oid) + 1;
    Needed = sizeof(*pInfo) + OidSize + ParametersSize + BitsSize;

    if (!pInfo)
    {
        *pcbInfo = Needed;
        Ok = TRUE;
    }
    else if (*pcbInfo < Needed)
    {
        *pcbInfo = Needed;
        SetLastError(ERROR_MORE_DATA);
    }
    else
    {
        Out = (PBYTE)(pInfo + 1);
        pInfo->Algorithm.pszObjId = (LPSTR)Out;
        memcpy(Out, Oid, OidSize);
        Out += OidSize;

        pInfo->Algorithm.Parameters.cbData = ParametersSize;
        pInfo->Algorithm.Parameters.pbData = Out;
        memcpy(Out, Parameters, ParametersSize);
        Out += ParametersSize;

        pInfo->PublicKey.cbData = BitsSize;
        pInfo->PublicKey.pbData = Out;
        pInfo->PublicKey.cUnusedBits = 0;
        memcpy(Out, Bits, BitsSize);

        *pcbInfo = Needed;
        Ok = TRUE;
    }

Cleanup:
    if (Bits)
    {
        if (LocalBits)
            CryptMemFree(Bits);
        else
            LocalFree(Bits);
    }
    CryptMemFree(Blob);
    return Ok;
}

/* Finding a CNG key for a certificate */

static
BOOL
FindKeyInProvider(
    _In_ const CNG_API *Api,
    _In_ PCCERT_CONTEXT Cert,
    _In_ NCRYPT_PROV_HANDLE Provider,
    _In_ LPWSTR ProviderName,
    _In_ DWORD KeyFlags)
{
    CRYPT_KEY_PROV_INFO Info;
    NCryptKeyName *Name;
    NCRYPT_KEY_HANDLE Key;
    SECURITY_STATUS Status;
    PVOID State = NULL;
    DWORD Error = NTE_NO_KEY;
    BOOL Found = FALSE;
    BOOL Ok = FALSE;

    while (!Found)
    {
        Name = NULL;
        Key = 0;

        Status = Api->EnumKeys(Provider, NULL, &Name, &State, KeyFlags);
        if (Status != ERROR_SUCCESS)
        {
            if (Status != NTE_NO_MORE_ITEMS)
                Error = Status;
            break;
        }

        Status = Api->OpenKey(Provider, &Key, Name->pszName, Name->dwLegacyKeySpec, KeyFlags);
        if (Status != ERROR_SUCCESS)
        {
            Key = 0;
            Error = Status;
        }
        else if (CngCompareCertAndKey(Cert, Key, Name->dwLegacyKeySpec))
        {
            Found = TRUE;
            ZeroMemory(&Info, sizeof(Info));
            Info.pwszContainerName = Name->pszName;
            Info.pwszProvName = ProviderName;
            Info.dwFlags = KeyFlags;
            Info.dwKeySpec = Name->dwLegacyKeySpec;

            Ok = CertSetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &Info);
            if (!Ok)
                Error = GetLastError();
        }

        if (Key)
            Api->FreeObject(Key);
        if (Name)
            Api->FreeBuffer(Name);
    }

    if (State)
        Api->FreeBuffer(State);
    if (!Ok)
        SetLastError(Error);
    return Ok;
}

BOOL
CngFindCertificateKeyProvInfo(
    _In_ PCCERT_CONTEXT Cert,
    _In_ DWORD Flags)
{
    const CNG_API *Api;
    NCryptProviderName *Providers = NULL;
    NCRYPT_PROV_HANDLE Provider;
    SECURITY_STATUS Status;
    DWORD Count = 0;
    DWORD Error = NTE_NO_KEY;
    DWORD Scope;
    DWORD Index;
    BOOL User;
    BOOL Found = FALSE;

    Api = CngGetApi();
    if (!Api)
        return FALSE;

    Status = Api->EnumStorageProviders(&Count, &Providers, 0);
    if (Status != ERROR_SUCCESS)
    {
        Error = Status;
        Count = 0;
    }

    for (Index = 0; Index < Count && !Found; Index++)
    {
        Provider = 0;
        Status = Api->OpenStorageProvider(&Provider, Providers[Index].pszName, 0);
        if (Status != ERROR_SUCCESS)
        {
            if (Error == NTE_NO_KEY)
                Error = Status;
            continue;
        }

        /* User keys first, then machine keys */
        Scope = Flags;
        while (Scope & (CRYPT_FIND_USER_KEYSET_FLAG | CRYPT_FIND_MACHINE_KEYSET_FLAG))
        {
            User = (Scope & CRYPT_FIND_USER_KEYSET_FLAG) != 0;
            Scope = User ? (Scope & ~CRYPT_FIND_USER_KEYSET_FLAG) : 0;

            Found = FindKeyInProvider(Api, Cert, Provider, Providers[Index].pszName,
                                      User ? 0 : NCRYPT_MACHINE_KEY_FLAG);
            if (Found)
                break;
            if (GetLastError() != NTE_NO_KEY)
                Error = GetLastError();
        }

        Api->FreeObject(Provider);
    }

    if (Providers)
        Api->FreeBuffer(Providers);
    if (!Found)
        SetLastError(Error);
    return Found;
}

/* Container names */

static
BOOL
NewRandomGuid(
    _Out_ GUID *Guid)
{
    NTSTATUS Status;

    Status = BCryptGenRandom(NULL, (PUCHAR)Guid, sizeof(*Guid), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    /* Version 4, RFC 4122 variant, as UuidCreate makes them */
    Guid->Data3 = (USHORT)((Guid->Data3 & 0x0FFF) | 0x4000);
    Guid->Data4[0] = (BYTE)((Guid->Data4[0] & 0x3F) | 0x80);
    return TRUE;
}

BOOL
CngNewContainerName(
    _Outptr_ PWSTR *Name)
{
    GUID Guid;
    PWSTR Text;

    *Name = NULL;
    if (!NewRandomGuid(&Guid))
        return FALSE;

    Text = CryptMemAlloc(39 * sizeof(WCHAR));
    if (!Text)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }

    _snwprintf(Text, 39, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             Guid.Data1, Guid.Data2, Guid.Data3, Guid.Data4[0], Guid.Data4[1], Guid.Data4[2],
             Guid.Data4[3], Guid.Data4[4], Guid.Data4[5], Guid.Data4[6], Guid.Data4[7]);
    *Name = Text;
    return TRUE;
}

/* Self signed certificates */

static
PWSTR
GetProvParamString(
    _In_ HCRYPTPROV Provider,
    _In_ DWORD Param)
{
    PSTR Ansi;
    PWSTR Wide = NULL;
    DWORD Size = 0;
    int Length;

    if (!CryptGetProvParam(Provider, Param, NULL, &Size, 0))
        return NULL;

    Ansi = CryptMemAlloc(Size);
    if (!Ansi)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }

    if (CryptGetProvParam(Provider, Param, (BYTE *)Ansi, &Size, 0))
    {
        Length = MultiByteToWideChar(CP_ACP, 0, Ansi, -1, NULL, 0);
        if (Length > 0)
        {
            Wide = CryptMemAlloc(Length * sizeof(WCHAR));
            if (Wide)
                MultiByteToWideChar(CP_ACP, 0, Ansi, -1, Wide, Length);
            else
                SetLastError(ERROR_OUTOFMEMORY);
        }
    }

    CryptMemFree(Ansi);
    return Wide;
}

/* Builds the key provider info of a CAPI context from its own parameters. */
static
BOOL
SetCapiKeyProvInfo(
    _In_ PCCERT_CONTEXT Cert,
    _In_ HCRYPTPROV Provider,
    _In_ DWORD KeySpec)
{
    CRYPT_KEY_PROV_INFO Info;
    DWORD Size;
    BOOL Ok = FALSE;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwKeySpec = KeySpec;

    Info.pwszProvName = GetProvParamString(Provider, PP_NAME);
    if (!Info.pwszProvName)
        goto Cleanup;

    Info.pwszContainerName = GetProvParamString(Provider, PP_CONTAINER);
    if (!Info.pwszContainerName)
        goto Cleanup;

    Size = sizeof(Info.dwProvType);
    if (!CryptGetProvParam(Provider, PP_PROVTYPE, (BYTE *)&Info.dwProvType, &Size, 0))
        goto Cleanup;

    Ok = CertSetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &Info);

Cleanup:
    CryptMemFree(Info.pwszProvName);
    CryptMemFree(Info.pwszContainerName);
    return Ok;
}

/* Picks SHA-1 with the key's algorithm when the caller names no signature algorithm. */
static
LPSTR
DefaultSignatureOid(
    _In_ PCERT_PUBLIC_KEY_INFO PublicKey)
{
    if (!strcmp(PublicKey->Algorithm.pszObjId, szOID_RSA_RSA))
        return (LPSTR)szOID_RSA_SHA1RSA;
    if (!strcmp(PublicKey->Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY))
        return (LPSTR)szOID_ECDSA_SHA1;
    return (LPSTR)szOID_OIWSEC_sha1RSASign;
}

PCCERT_CONTEXT
WINAPI
CertCreateSelfSignCertificate(
    _In_opt_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE hCryptProvOrNCryptKey,
    _In_ PCERT_NAME_BLOB pSubjectIssuerBlob,
    _In_ DWORD dwFlags,
    _In_opt_ PCRYPT_KEY_PROV_INFO pKeyProvInfo,
    _In_opt_ PCRYPT_ALGORITHM_IDENTIFIER pSignatureAlgorithm,
    _In_opt_ PSYSTEMTIME pStartTime,
    _In_opt_ PSYSTEMTIME pEndTime,
    _In_opt_ PCERT_EXTENSIONS pExtensions)
{
    const CNG_API *Api;
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Key = hCryptProvOrNCryptKey;
    NCRYPT_PROV_HANDLE Provider = 0;
    PCERT_PUBLIC_KEY_INFO PublicKey = NULL;
    CRYPT_ALGORITHM_IDENTIFIER Algorithm;
    CERT_SIGNED_CONTENT_INFO Signed;
    PCCERT_CONTEXT Context = NULL;
    CERT_INFO Info;
    HCRYPTKEY UserKey = 0;
    SECURITY_STATUS Status;
    ULARGE_INTEGER Time;
    GUID Serial;
    WCHAR ContainerName[37];
    PBYTE ToBeSigned = NULL;
    DWORD ToBeSignedSize = 0;
    PBYTE Signature = NULL;
    DWORD SignatureSize = 0;
    PBYTE Encoded = NULL;
    DWORD EncodedSize = 0;
    DWORD PublicKeySize = 0;
    DWORD KeySpec;
    DWORD Error;
    BOOL Owned = FALSE;
    BOOL IsNcrypt = FALSE;
    BOOL Ok = FALSE;

    TRACE("(%08Ix, %p, %08lx, %p, %p, %p, %p, %p)\n", hCryptProvOrNCryptKey, pSubjectIssuerBlob, dwFlags,
          pKeyProvInfo, pSignatureAlgorithm, pStartTime, pEndTime, pExtensions);

    Error = GetLastError();
    KeySpec = pKeyProvInfo ? pKeyProvInfo->dwKeySpec : AT_SIGNATURE;

    if (Key)
    {
        IsNcrypt = CngIsKeyHandle(Key);
    }
    else if (pKeyProvInfo && !pKeyProvInfo->dwProvType)
    {
        /* Key provider info of type zero names a CNG key */
        Owned = TRUE;
        IsNcrypt = TRUE;

        Api = CngGetApi();
        if (!Api)
            goto Cleanup;

        Status = Api->OpenStorageProvider(&Provider, pKeyProvInfo->pwszProvName, 0);
        if (Status == ERROR_SUCCESS)
        {
            Status = Api->OpenKey(Provider, (NCRYPT_KEY_HANDLE *)&Key, pKeyProvInfo->pwszContainerName,
                                  KeySpec == CERT_NCRYPT_KEY_SPEC ? 0 : KeySpec, pKeyProvInfo->dwFlags);
        }
        if (Status != ERROR_SUCCESS)
        {
            Key = 0;
            SetLastError(Status);
            goto Cleanup;
        }
    }
    else
    {
        Owned = TRUE;
        if (pKeyProvInfo)
        {
            if (!CryptAcquireContextW(&Key, pKeyProvInfo->pwszContainerName, pKeyProvInfo->pwszProvName,
                                      pKeyProvInfo->dwProvType, pKeyProvInfo->dwFlags) &&
                !CryptAcquireContextW(&Key, pKeyProvInfo->pwszContainerName, pKeyProvInfo->pwszProvName,
                                      pKeyProvInfo->dwProvType, pKeyProvInfo->dwFlags | CRYPT_NEWKEYSET))
            {
                Key = 0;
                goto Cleanup;
            }
        }
        else
        {
            /* A fresh container in the default RSA provider */
            if (!NewRandomGuid(&Serial))
                goto Cleanup;

            _snwprintf(ContainerName, ARRAY_SIZE(ContainerName), L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                     Serial.Data1, Serial.Data2, Serial.Data3, Serial.Data4[0], Serial.Data4[1],
                     Serial.Data4[2], Serial.Data4[3], Serial.Data4[4], Serial.Data4[5],
                     Serial.Data4[6], Serial.Data4[7]);
            if (!CryptAcquireContextW(&Key, ContainerName, NULL, PROV_RSA_FULL, CRYPT_NEWKEYSET))
            {
                Key = 0;
                goto Cleanup;
            }
        }

        if (!CryptGetUserKey(Key, KeySpec, &UserKey) && !CryptGenKey(Key, KeySpec, 0, &UserKey))
        {
            UserKey = 0;
            goto Cleanup;
        }
    }

    if (!CryptExportPublicKeyInfoEx(Key, KeySpec, X509_ASN_ENCODING, NULL, dwFlags & SELF_SIGN_EXPORT_FLAGS, NULL, NULL,
                                    &PublicKeySize))
    {
        goto Cleanup;
    }

    PublicKey = CryptMemAlloc(PublicKeySize);
    if (!PublicKey)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto Cleanup;
    }
    if (!CryptExportPublicKeyInfoEx(Key, KeySpec, X509_ASN_ENCODING, NULL, dwFlags & SELF_SIGN_EXPORT_FLAGS,
                                    NULL, PublicKey, &PublicKeySize))
    {
        goto Cleanup;
    }

    if (pSignatureAlgorithm)
    {
        Algorithm = *pSignatureAlgorithm;
    }
    else
    {
        ZeroMemory(&Algorithm, sizeof(Algorithm));
        Algorithm.pszObjId = DefaultSignatureOid(PublicKey);
    }

    /* The serial is a random UUID read as a positive little endian integer */
    if (!NewRandomGuid(&Serial))
        goto Cleanup;
    Serial.Data4[7] &= 0x7F;
    if (!Serial.Data4[7])
        Serial.Data4[7] = 0x61;
    else if (!(Serial.Data4[7] & 0xF0))
        Serial.Data4[7] |= 0x10;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwVersion = CERT_V3;
    Info.SerialNumber.cbData = sizeof(Serial);
    Info.SerialNumber.pbData = (BYTE *)&Serial;
    Info.SignatureAlgorithm = Algorithm;
    Info.Issuer = *pSubjectIssuerBlob;
    Info.Subject = *pSubjectIssuerBlob;
    Info.SubjectPublicKeyInfo = *PublicKey;
    if (pExtensions)
    {
        Info.cExtension = pExtensions->cExtension;
        Info.rgExtension = pExtensions->rgExtension;
    }

    if (pStartTime)
    {
        if (!SystemTimeToFileTime(pStartTime, &Info.NotBefore))
            goto Cleanup;
    }
    else
    {
        GetSystemTimeAsFileTime(&Info.NotBefore);
    }

    if (pEndTime)
    {
        if (!SystemTimeToFileTime(pEndTime, &Info.NotAfter))
            goto Cleanup;
    }
    else
    {
        Time.LowPart = Info.NotBefore.dwLowDateTime;
        Time.HighPart = Info.NotBefore.dwHighDateTime;
        Time.QuadPart += SELF_SIGN_VALIDITY;
        Info.NotAfter.dwLowDateTime = Time.LowPart;
        Info.NotAfter.dwHighDateTime = Time.HighPart;
    }

    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &Info, CRYPT_ENCODE_ALLOC_FLAG, NULL,
                             &ToBeSigned, &ToBeSignedSize))
    {
        ToBeSigned = NULL;
        goto Cleanup;
    }

    ZeroMemory(&Signed, sizeof(Signed));
    Signed.ToBeSigned.cbData = ToBeSignedSize;
    Signed.ToBeSigned.pbData = ToBeSigned;
    Signed.SignatureAlgorithm = Algorithm;

    if (dwFlags & CERT_CREATE_SELFSIGN_NO_SIGN)
    {
        /* Unsigned certificates carry a one byte placeholder signature */
        Signed.Signature.cbData = 1;
        Signed.Signature.pbData = (BYTE *)&Signed.ToBeSigned.cbData;
    }
    else
    {
        if (!CryptSignCertificate(Key, KeySpec, X509_ASN_ENCODING, ToBeSigned, ToBeSignedSize, &Algorithm, NULL,
                                  NULL, &SignatureSize))
        {
            goto Cleanup;
        }

        Signature = CryptMemAlloc(SignatureSize);
        if (!Signature)
        {
            SetLastError(ERROR_OUTOFMEMORY);
            goto Cleanup;
        }
        if (!CryptSignCertificate(Key, KeySpec, X509_ASN_ENCODING, ToBeSigned, ToBeSignedSize, &Algorithm, NULL,
                                  Signature, &SignatureSize))
        {
            goto Cleanup;
        }

        Signed.Signature.cbData = SignatureSize;
        Signed.Signature.pbData = Signature;
    }

    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_CERT, &Signed, CRYPT_ENCODE_ALLOC_FLAG, NULL, &Encoded,
                             &EncodedSize))
    {
        Encoded = NULL;
        goto Cleanup;
    }

    Context = CertCreateCertificateContext(X509_ASN_ENCODING, Encoded, EncodedSize);
    if (!Context)
        goto Cleanup;

    if (!(dwFlags & CERT_CREATE_SELFSIGN_NO_KEY_INFO))
    {
        if (pKeyProvInfo)
        {
            if (!CertSetCertificateContextProperty(Context, CERT_KEY_PROV_INFO_PROP_ID, 0, pKeyProvInfo))
                goto Cleanup;
        }
        else if (IsNcrypt)
        {
            if (!CryptFindCertificateKeyProvInfo(Context, CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG, NULL))
                goto Cleanup;
        }
        else if (!SetCapiKeyProvInfo(Context, Key, KeySpec))
        {
            goto Cleanup;
        }
    }

    Ok = TRUE;

Cleanup:
    if (!Ok)
    {
        Error = GetLastError();
        if (!Error)
            Error = (DWORD)E_UNEXPECTED;
        if (Context)
        {
            CertFreeCertificateContext(Context);
            Context = NULL;
        }
    }

    if (UserKey)
        CryptDestroyKey(UserKey);
    if (Owned && Key)
    {
        if (IsNcrypt)
            CngFreeHandle(Key);
        else
            CryptReleaseContext(Key, 0);
    }
    if (Provider)
        CngFreeHandle(Provider);

    CryptMemFree(PublicKey);
    CryptMemFree(Signature);
    if (ToBeSigned)
        LocalFree(ToBeSigned);
    if (Encoded)
        LocalFree(Encoded);

    SetLastError(Error);
    return Context;
}
