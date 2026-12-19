/*
 * PROJECT:     ReactOS TS Service Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LSA mode half: server side of the CredSSP exchange (MS-CSSP 3.1.5)
 */

#include "tspkg.h"

#include <wincred.h>

WINE_DEFAULT_DEBUG_CHANNEL(tspkg);

/* lsasrv, delay loaded */
NTSTATUS
NTAPI
LsaIOpenFullTokenByFilteredTokenLogonId(
    _In_ PLUID FilteredLogonId,
    _In_ SECURITY_IMPERSONATION_LEVEL ImpersonationLevel,
    _Out_ PHANDLE FullToken);

/* Credentials taken out of an authInfo field */
typedef struct _TSP_CLIENT_CREDS
{
    UNICODE_STRING UserName;
    UNICODE_STRING DomainName;
    UNICODE_STRING Password;
} TSP_CLIENT_CREDS, *PTSP_CLIENT_CREDS;

const CHAR TspClientToServer[] = "CredSSP Client-To-Server Binding Hash";
const CHAR TspServerToClient[] = "CredSSP Server-To-Client Binding Hash";

PLSA_SECPKG_FUNCTION_TABLE TspLsaFunctions;
static BOOLEAN TspInLsa;

/* AllowEncryptionOracle: 0 refuses old clients, 1 and below refuse old servers */
ULONG TspEncryptionOracle = 1;
ULONG TspCacheCrlIgnoreUnknown;
ULONG TspIgnoreServerAuthEku;
ULONG TspDisableLoopback;

static HKEY TspWatchKeys[2];
static HANDLE TspWatchEvent;
static HANDLE TspWatchWait;


/* HELPERS *****************************************************************/

PVOID
TspAlloc(
    _In_ SIZE_T Size)
{
    PVOID Buffer;

    if (TspInLsa)
        Buffer = TspLsaFunctions->AllocatePrivateHeap(Size);
    else if (TspDllFunctions != NULL)
        Buffer = TspDllFunctions->AllocateHeap((ULONG)Size);
    else
        Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);

    if (Buffer != NULL)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}


VOID
TspFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer == NULL)
        return;

    if (TspInLsa)
        TspLsaFunctions->FreePrivateHeap(Buffer);
    else if (TspDllFunctions != NULL)
        TspDllFunctions->FreeHeap(Buffer);
    else
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}


VOID
TspFreeSecret(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Size)
{
    if (Buffer == NULL)
        return;

    RtlSecureZeroMemory(Buffer, Size);
    TspFree(Buffer);
}


static
ULONG
TspQueryDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ ULONG Default,
    _Out_ PBOOLEAN Found)
{
    DWORD Type;
    DWORD Data;
    DWORD Size = sizeof(Data);

    *Found = FALSE;
    if (Key == NULL)
        return Default;

    if (RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Data, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD || Size != sizeof(Data))
    {
        return Default;
    }

    *Found = TRUE;
    return Data;
}


#define TSP_POLICY_PARAMETERS   L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System\\CredSSP\\Parameters"
#define TSP_LSA_PARAMETERS      L"System\\CurrentControlSet\\Control\\Lsa\\CredSSP"

typedef struct _TSP_PARAMETER
{
    PCWSTR Name;
    PULONG Value;
    ULONG Default;
} TSP_PARAMETER;

static const TSP_PARAMETER TspParameters[] =
{
    {L"UseCachedCRLOnlyAndIgnoreRevocationUnknownErrors", &TspCacheCrlIgnoreUnknown, 0},
    {L"IgnoreTSServerAuthEKU", &TspIgnoreServerAuthEku, 0},
    {L"DisableLoopback", &TspDisableLoopback, 0},
    {L"AllowEncryptionOracle", &TspEncryptionOracle, 1}
};


/* Policy wins over the LSA parameter key; a missing value keeps the default */
static
VOID
TspReadParameters(VOID)
{
    HKEY PolicyKey = NULL;
    HKEY ParameterKey = NULL;
    DWORD ValueCount = 0;
    BOOLEAN Found;
    ULONG Value;
    ULONG Index;

    RegOpenKeyExW(HKEY_LOCAL_MACHINE, TSP_POLICY_PARAMETERS, 0, KEY_READ, &PolicyKey);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, TSP_LSA_PARAMETERS, 0, KEY_READ, &ParameterKey) == ERROR_SUCCESS)
    {
        /* An empty parameter key is the same as no key */
        if (RegQueryInfoKeyW(ParameterKey, NULL, NULL, NULL, NULL, NULL, NULL,
                             &ValueCount, NULL, NULL, NULL, NULL) == ERROR_SUCCESS &&
            ValueCount == 0)
        {
            RegCloseKey(ParameterKey);
            ParameterKey = NULL;
        }
    }

    for (Index = 0; Index < ARRAYSIZE(TspParameters); Index++)
    {
        Value = TspQueryDword(PolicyKey, TspParameters[Index].Name, TspParameters[Index].Default, &Found);
        if (!Found)
            Value = TspQueryDword(ParameterKey, TspParameters[Index].Name, TspParameters[Index].Default, &Found);
        *TspParameters[Index].Value = Value;
    }

    if (PolicyKey != NULL)
        RegCloseKey(PolicyKey);
    if (ParameterKey != NULL)
        RegCloseKey(ParameterKey);
}


static
VOID
TspArmParameterWatch(VOID)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(TspWatchKeys); Index++)
    {
        if (TspWatchKeys[Index] == NULL)
            continue;

        RegNotifyChangeKeyValue(TspWatchKeys[Index],
                                TRUE,
                                REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                                TspWatchEvent,
                                TRUE);
    }
}


static
VOID
CALLBACK
TspParametersChanged(
    _In_opt_ PVOID Parameter,
    _In_ BOOLEAN TimedOut)
{
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(TimedOut);

    TspReadParameters();
    TspArmParameterWatch();
}


/**
 * @brief Re-reads the CredSSP parameters whenever their keys change.
 *
 * The policy key may not exist yet, so its parent is watched instead.
 */
static
VOID
TspWatchParameters(VOID)
{
    RegOpenKeyExW(HKEY_LOCAL_MACHINE, TSP_LSA_PARAMETERS, 0, KEY_NOTIFY, &TspWatchKeys[0]);
    RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                  L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                  0,
                  KEY_NOTIFY,
                  &TspWatchKeys[1]);

    TspWatchEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (TspWatchEvent == NULL)
        return;

    TspArmParameterWatch();

    if (!RegisterWaitForSingleObject(&TspWatchWait,
                                     TspWatchEvent,
                                     TspParametersChanged,
                                     NULL,
                                     INFINITE,
                                     WT_EXECUTEINPERSISTENTTHREAD))
    {
        WARN("Parameter changes will not be seen (%lu)\n", GetLastError());
    }
}


VOID
TspDereferenceCredential(
    _In_ PTSP_CREDENTIAL Credential)
{
    if (InterlockedDecrement(&Credential->References) != 0)
        return;

    FreeCredentialsHandle(&Credential->Inner);
    TspFreePrimaryCreds(Credential->Supplied);
    TspFreePrimaryCreds(Credential->Default);
    TspFree(Credential);
}


PSecBuffer
TspFindToken(
    _In_ PSecBufferDesc Desc,
    _In_ ULONG Skip)
{
    ULONG Index;

    for (Index = 0; Index < Desc->cBuffers; Index++)
    {
        if ((Desc->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK) != SECBUFFER_TOKEN)
            continue;

        if (Skip == 0)
            return &Desc->pBuffers[Index];

        Skip -= 1;
    }

    return NULL;
}


/* CERTIFICATE *************************************************************/

static
NTSTATUS
TspFindCertificateByHash(
    _In_reads_(20) PBYTE Hash,
    _In_ PCWSTR StoreName,
    _In_ BOOLEAN Machine,
    _Out_ PCCERT_CONTEXT *Certificate)
{
    CRYPT_HASH_BLOB HashBlob;
    HCERTSTORE Store;

    *Certificate = NULL;

    Store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W,
                          0,
                          0,
                          (Machine ? CERT_SYSTEM_STORE_LOCAL_MACHINE : CERT_SYSTEM_STORE_CURRENT_USER) |
                          CERT_STORE_READONLY_FLAG,
                          StoreName);
    if (Store == NULL)
        return SEC_E_NO_CREDENTIALS;

    HashBlob.cbData = 20;
    HashBlob.pbData = Hash;
    *Certificate = CertFindCertificateInStore(Store,
                                              X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                              0,
                                              CERT_FIND_SHA1_HASH,
                                              &HashBlob,
                                              NULL);
    CertCloseStore(Store, 0);

    return (*Certificate != NULL) ? STATUS_SUCCESS : SEC_E_NO_CREDENTIALS;
}


/**
 * @brief Takes the server public key out of the certificate blob credssp.dll passes in.
 *
 * The blob is {format, size, data}. The key is the subjectPublicKey bits,
 * which is what the client binds into pubKeyAuth.
 */
static
NTSTATUS
TspGetPublicKey(
    _In_ PSecBuffer Blob,
    _Out_ PUCHAR *Key,
    _Out_ PULONG KeyLength)
{
    PULONG Header = Blob->pvBuffer;
    PCCERT_CONTEXT Certificate = NULL;
    PSCHANNEL_CERT_HASH Hash;
    PSCHANNEL_CERT_HASH_STORE HashStore;
    PCRYPT_BIT_BLOB Bits;
    NTSTATUS Status;

    *Key = NULL;
    *KeyLength = 0;

    if (Header == NULL || Blob->cbBuffer <= 3 * sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    switch (Header[0])
    {
        case TSP_CERT_BLOB_ENCODED:
            if (Header[1] >= MAXULONG - 3 * sizeof(ULONG))
                return STATUS_INTEGER_OVERFLOW;
            if (Blob->cbBuffer < Header[1] + 3 * sizeof(ULONG) || Header[1] == 0)
                return STATUS_INVALID_PARAMETER;

            Certificate = CertCreateCertificateContext(X509_ASN_ENCODING,
                                                       (PBYTE)&Header[2],
                                                       Header[1]);
            if (Certificate == NULL)
                return STATUS_INVALID_PARAMETER;
            break;

        case TSP_CERT_BLOB_HASH:
            if (Blob->cbBuffer < sizeof(*Hash) + 3 * sizeof(ULONG) || Header[1] != sizeof(*Hash))
                return STATUS_INVALID_PARAMETER;

            Hash = (PSCHANNEL_CERT_HASH)&Header[2];
            Status = TspFindCertificateByHash(Hash->ShaHash,
                                              L"MY",
                                              (Hash->dwFlags & SCH_MACHINE_CERT_HASH) != 0,
                                              &Certificate);
            if (!NT_SUCCESS(Status))
                return Status;
            break;

        case TSP_CERT_BLOB_HASH_STORE:
            if (Blob->cbBuffer < sizeof(*HashStore) + 3 * sizeof(ULONG) || Header[1] != sizeof(*HashStore))
                return STATUS_INVALID_PARAMETER;

            HashStore = (PSCHANNEL_CERT_HASH_STORE)&Header[2];
            HashStore->pwszStoreName[ARRAYSIZE(HashStore->pwszStoreName) - 1] = UNICODE_NULL;
            Status = TspFindCertificateByHash(HashStore->ShaHash,
                                              HashStore->pwszStoreName,
                                              (HashStore->dwFlags & SCH_MACHINE_CERT_HASH) != 0,
                                              &Certificate);
            if (!NT_SUCCESS(Status))
                return Status;
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    Bits = &Certificate->pCertInfo->SubjectPublicKeyInfo.PublicKey;
    *Key = TspAlloc(max(Bits->cbData, 1));
    if (*Key == NULL)
    {
        CertFreeCertificateContext(Certificate);
        return STATUS_NO_MEMORY;
    }

    RtlCopyMemory(*Key, Bits->pbData, Bits->cbData);
    *KeyLength = Bits->cbData;

    CertFreeCertificateContext(Certificate);
    return STATUS_SUCCESS;
}


/* INNER CONTEXT CRYPTO ****************************************************/

/* The client wraps pubKeyAuth and authInfo as signature followed by data */
NTSTATUS
TspDecrypt(
    _In_ PCtxtHandle Inner,
    _In_ PTSP_BLOB Input,
    _Out_ PUCHAR *Output,
    _Out_ PULONG OutputLength)
{
    SecBuffer Buffers[2];
    SecBufferDesc Desc;
    PUCHAR Copy;
    ULONG Qop = 0;
    NTSTATUS Status;

    *Output = NULL;
    *OutputLength = 0;

    if (Input->Data == NULL || Input->Length == 0)
        return STATUS_INVALID_PARAMETER;

    Copy = TspAlloc(Input->Length);
    if (Copy == NULL)
        return STATUS_NO_MEMORY;
    RtlCopyMemory(Copy, Input->Data, Input->Length);

    Buffers[0].BufferType = SECBUFFER_STREAM;
    Buffers[0].cbBuffer = Input->Length;
    Buffers[0].pvBuffer = Copy;
    Buffers[1].BufferType = SECBUFFER_DATA;
    Buffers[1].cbBuffer = 0;
    Buffers[1].pvBuffer = NULL;
    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = ARRAYSIZE(Buffers);
    Desc.pBuffers = Buffers;

    Status = DecryptMessage(Inner, &Desc, 0, &Qop);
    if (NT_SUCCESS(Status))
    {
        if (Buffers[1].BufferType != SECBUFFER_DATA)
        {
            Status = SEC_E_INVALID_TOKEN;
        }
        else if (Buffers[1].pvBuffer != NULL && Buffers[1].cbBuffer != 0)
        {
            *Output = TspAlloc(Buffers[1].cbBuffer);
            if (*Output == NULL)
            {
                Status = STATUS_NO_MEMORY;
            }
            else
            {
                RtlCopyMemory(*Output, Buffers[1].pvBuffer, Buffers[1].cbBuffer);
                *OutputLength = Buffers[1].cbBuffer;
            }
        }
    }

    TspFreeSecret(Copy, Input->Length);
    return Status;
}


NTSTATUS
TspEncrypt(
    _In_ PCtxtHandle Inner,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_BLOB Output)
{
    SecPkgContext_Sizes Sizes;
    SecBuffer Buffers[3];
    SecBufferDesc Desc;
    PUCHAR Work;
    PUCHAR Cursor;
    ULONG Total;
    ULONG Index;
    NTSTATUS Status;

    Output->Data = NULL;
    Output->Length = 0;

    Status = QueryContextAttributesW(Inner, SECPKG_ATTR_SIZES, &Sizes);
    if (!NT_SUCCESS(Status))
        return Status;

    Total = Sizes.cbSecurityTrailer + Sizes.cbBlockSize;
    if (Total < Sizes.cbSecurityTrailer || Total + Length < Length)
        return STATUS_INTEGER_OVERFLOW;
    Total += Length;

    Work = TspAlloc(max(Total, 1));
    if (Work == NULL)
        return STATUS_NO_MEMORY;

    Buffers[0].BufferType = SECBUFFER_TOKEN;
    Buffers[0].cbBuffer = Sizes.cbSecurityTrailer;
    Buffers[0].pvBuffer = Work;
    Buffers[1].BufferType = SECBUFFER_DATA;
    Buffers[1].cbBuffer = Length;
    Buffers[1].pvBuffer = Work + Sizes.cbSecurityTrailer;
    Buffers[2].BufferType = SECBUFFER_PADDING;
    Buffers[2].cbBuffer = Sizes.cbBlockSize;
    Buffers[2].pvBuffer = Work + Sizes.cbSecurityTrailer + Length;
    RtlCopyMemory(Buffers[1].pvBuffer, Data, Length);

    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = ARRAYSIZE(Buffers);
    Desc.pBuffers = Buffers;

    Status = EncryptMessage(Inner, 0, &Desc, 0);
    if (NT_SUCCESS(Status))
    {
        Total = Buffers[0].cbBuffer + Buffers[1].cbBuffer + Buffers[2].cbBuffer;
        Output->Data = TspAlloc(max(Total, 1));
        if (Output->Data == NULL)
        {
            Status = STATUS_NO_MEMORY;
        }
        else
        {
            /* The pieces may have shrunk, so pack them back to back */
            Cursor = Output->Data;
            for (Index = 0; Index < ARRAYSIZE(Buffers); Index++)
            {
                RtlCopyMemory(Cursor, Buffers[Index].pvBuffer, Buffers[Index].cbBuffer);
                Cursor += Buffers[Index].cbBuffer;
            }
            Output->Length = Total;
        }
    }

    TspFreeSecret(Work, max(Sizes.cbSecurityTrailer + Sizes.cbBlockSize + Length, 1));
    return Status;
}


NTSTATUS
TspSha256(
    _In_ PCSTR Label,
    _In_reads_(TSP_NONCE_SIZE) PUCHAR Nonce,
    _In_reads_bytes_(KeyLength) PUCHAR Key,
    _In_ ULONG KeyLength,
    _Out_writes_(TSP_HASH_SIZE) PUCHAR Hash)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_HASH_HANDLE Handle = NULL;
    PUCHAR Object = NULL;
    ULONG ObjectLength = 0;
    ULONG DigestLength = 0;
    ULONG Returned;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptGetProperty(Algorithm, BCRYPT_OBJECT_LENGTH, (PUCHAR)&ObjectLength,
                               sizeof(ObjectLength), &Returned, 0);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptGetProperty(Algorithm, BCRYPT_HASH_LENGTH, (PUCHAR)&DigestLength,
                                   sizeof(DigestLength), &Returned, 0);
    }
    if (NT_SUCCESS(Status) && DigestLength != TSP_HASH_SIZE)
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
    {
        Object = TspAlloc(max(ObjectLength, 1));
        if (Object == NULL)
            Status = STATUS_NO_MEMORY;
    }

    if (NT_SUCCESS(Status))
        Status = BCryptCreateHash(Algorithm, &Handle, Object, ObjectLength, NULL, 0, 0);

    /* The label is hashed with its terminating NUL */
    if (NT_SUCCESS(Status))
        Status = BCryptHashData(Handle, (PUCHAR)Label, (ULONG)strlen(Label) + 1, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptHashData(Handle, Nonce, TSP_NONCE_SIZE, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptHashData(Handle, Key, KeyLength, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptFinishHash(Handle, Hash, TSP_HASH_SIZE, 0);

    if (Handle != NULL)
        BCryptDestroyHash(Handle);
    TspFree(Object);
    BCryptCloseAlgorithmProvider(Algorithm, 0);
    return Status;
}


/* CREDENTIALS FROM authInfo ***********************************************/

static
NTSTATUS
TspBlobToString(
    _In_ PTSP_BLOB Blob,
    _Out_ PUNICODE_STRING String)
{
    ULONG Length = Blob->Length & ~1UL;

    RtlZeroMemory(String, sizeof(*String));
    if (Length > UNICODE_STRING_MAX_BYTES - sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;

    String->Buffer = TspAlloc(Length + sizeof(WCHAR));
    if (String->Buffer == NULL)
        return STATUS_NO_MEMORY;

    RtlCopyMemory(String->Buffer, Blob->Data, Length);
    String->Length = (USHORT)Length;
    String->MaximumLength = (USHORT)(Length + sizeof(WCHAR));
    return STATUS_SUCCESS;
}


static
VOID
TspFreeClientCreds(
    _Inout_ PTSP_CLIENT_CREDS Creds)
{
    TspFreeSecret(Creds->UserName.Buffer, Creds->UserName.MaximumLength);
    TspFreeSecret(Creds->DomainName.Buffer, Creds->DomainName.MaximumLength);
    TspFreeSecret(Creds->Password.Buffer, Creds->Password.MaximumLength);
    RtlZeroMemory(Creds, sizeof(*Creds));
}


/* Asks the authenticated identity for its domain, like GetUserNameEx under impersonation */
static
NTSTATUS
TspDomainFromContext(
    _In_ PCtxtHandle Inner,
    _Out_ PUNICODE_STRING Domain)
{
    WCHAR Name[257];
    ULONG Size = ARRAYSIZE(Name);
    PWSTR Separator;
    BOOL Success;
    TSP_BLOB Blob;

    RtlZeroMemory(Domain, sizeof(*Domain));

    if (ImpersonateSecurityContext(Inner) != SEC_E_OK)
        return STATUS_UNSUCCESSFUL;

    Success = GetUserNameExW(NameDnsDomain, Name, &Size);
    if (!Success && GetLastError() == ERROR_NONE_MAPPED)
    {
        Size = ARRAYSIZE(Name);
        Success = GetUserNameExW(NameSamCompatible, Name, &Size);
    }
    RevertToSelf();

    if (!Success || Size == 0)
        return STATUS_UNSUCCESSFUL;

    Name[ARRAYSIZE(Name) - 1] = UNICODE_NULL;
    Separator = wcschr(Name, L'\\');
    if (Separator == NULL)
        return STATUS_UNSUCCESSFUL;

    Blob.Data = (PUCHAR)Name;
    Blob.Length = (ULONG)((Separator - Name) * sizeof(WCHAR));
    return TspBlobToString(&Blob, Domain);
}


static
NTSTATUS
TspParseClientCreds(
    _In_ PTSP_CONTEXT Context,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_CLIENT_CREDS Creds)
{
    TSP_PASSWORD_CREDS Password;
    TSP_BLOB Inner;
    LONG CredType;
    NTSTATUS Status;

    RtlZeroMemory(Creds, sizeof(*Creds));

    if (!TspDecodeCredentials(Data, Length, &CredType, &Inner))
        return STATUS_INVALID_PARAMETER;

    switch (CredType)
    {
        case TSP_CRED_PASSWORD:
            break;

        case TSP_CRED_SMARTCARD:
        case TSP_CRED_LOOPBACK:
        case TSP_CRED_REMOTE_GUARD:
            WARN("credType %ld is not supported\n", CredType);
            return SEC_E_UNSUPPORTED_FUNCTION;

        default:
            return SEC_E_INVALID_TOKEN;
    }

    if (!TspDecodePasswordCreds(Inner.Data, Inner.Length, &Password))
        return STATUS_INVALID_PARAMETER;

    /* The authenticated identity decides the domain when it can be named */
    Status = TspDomainFromContext(&Context->Inner, &Creds->DomainName);
    if (!NT_SUCCESS(Status))
        Status = TspBlobToString(&Password.DomainName, &Creds->DomainName);
    if (NT_SUCCESS(Status))
        Status = TspBlobToString(&Password.UserName, &Creds->UserName);
    if (NT_SUCCESS(Status))
        Status = TspBlobToString(&Password.Password, &Creds->Password);

    if (!NT_SUCCESS(Status))
        TspFreeClientCreds(Creds);

    return Status;
}


/* MAPPING *****************************************************************/

static
VOID
TspPackString(
    _In_ PUCHAR Base,
    _Inout_ PULONG Offset,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length,
    _In_ BOOLEAN Terminate,
    _Out_ PTSP_PACKED_STRING Packed)
{
    Packed->Length = Length;
    Packed->Offset = *Offset;

    if (Length != 0)
        RtlCopyMemory(Base + *Offset, Data, Length);
    *Offset += Length;

    /* Terminated strings count their NUL */
    if (Terminate)
    {
        *(PWCHAR)(Base + *Offset) = UNICODE_NULL;
        *Offset += sizeof(WCHAR);
        Packed->Length += sizeof(WCHAR);
    }
}


/* Hands the identity tokens to the client and keeps none of them here */
static
NTSTATUS
TspPackTokens(
    _In_ PTSP_CONTEXT Context,
    _Inout_ PTSP_PACKED_CONTEXT Packed)
{
    SECPKG_CLIENT_INFO ClientInfo;
    TOKEN_ELEVATION_TYPE ElevationType;
    TOKEN_STATISTICS Statistics;
    HANDLE Token = NULL;
    HANDLE Full = NULL;
    HANDLE Identify = NULL;
    HANDLE ClientHandle;
    ULONG Returned;
    NTSTATUS Status;

    Status = QueryContextAttributesW(&Context->Inner, SECPKG_ATTR_ACCESS_TOKEN, &Token);
    if (Status != SEC_E_OK || Token == NULL)
    {
        ERR("No logon token from the inner context (0x%08lx)\n", Status);
        return STATUS_SUCCESS;
    }

    Status = TspLsaFunctions->GetClientInfo(&ClientInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(Token, TokenElevationType, &ElevationType, sizeof(ElevationType), &Returned);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ElevationType == TokenElevationTypeLimited)
    {
        /* The identify token and, for TCB callers, the full token come from the elevated half */
        Status = NtQueryInformationToken(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Returned);
        if (NT_SUCCESS(Status))
            Status = LsaIOpenFullTokenByFilteredTokenLogonId(&Statistics.AuthenticationId, SecurityImpersonation, &Full);
        if (!NT_SUCCESS(Status))
            return Status;

        if (ClientInfo.HasTcbPrivilege)
        {
            Status = TspLsaFunctions->DuplicateHandle(Full, &ClientHandle);
            if (!NT_SUCCESS(Status))
                goto Quit;
            Packed->FullToken = (ULONG64)(ULONG_PTR)ClientHandle;
        }
    }

    if (!DuplicateToken((Full != NULL) ? Full : Token, SecurityIdentification, &Identify))
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Status = TspLsaFunctions->DuplicateHandle(Identify, &ClientHandle);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Packed->IdentifyToken = (ULONG64)(ULONG_PTR)ClientHandle;

    Status = TspLsaFunctions->DuplicateHandle(Token, &ClientHandle);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Packed->Token = (ULONG64)(ULONG_PTR)ClientHandle;

Quit:
    if (Identify != NULL)
        CloseHandle(Identify);
    if (Full != NULL)
        CloseHandle(Full);
    return Status;
}


/* The password goes to the client in CredProtect form, sealed to this logon */
static
NTSTATUS
TspProtectPassword(
    _In_ PUNICODE_STRING Password,
    _Out_ PWSTR *Protected,
    _Out_ PULONG ProtectedLength)
{
    PWSTR Clear;
    PWSTR Output = NULL;
    DWORD Chars = 0;
    DWORD ClearChars;
    NTSTATUS Status = STATUS_SUCCESS;

    *Protected = NULL;
    *ProtectedLength = 0;

    ClearChars = Password->Length / sizeof(WCHAR) + 1;
    Clear = TspAlloc(ClearChars * sizeof(WCHAR));
    if (Clear == NULL)
        return STATUS_NO_MEMORY;
    RtlCopyMemory(Clear, Password->Buffer, Password->Length);

    if (CredProtectW(FALSE, Clear, ClearChars, NULL, &Chars, NULL) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    Output = TspAlloc(Chars * sizeof(WCHAR));
    if (Output == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    if (!CredProtectW(FALSE, Clear, ClearChars, Output, &Chars, NULL))
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    *Protected = Output;
    *ProtectedLength = (ULONG)wcslen(Output) * sizeof(WCHAR);
    Output = NULL;

Quit:
    TspFreeSecret(Clear, ClearChars * sizeof(WCHAR));
    TspFree(Output);
    return Status;
}


/**
 * @brief Builds the packed context handed to the user mode half.
 *
 * Server contexts carry the delegated credentials and the logon tokens,
 * client contexts only the package and the server trust status.
 */
static
NTSTATUS
TspPackContext(
    _In_ PTSP_CONTEXT Context,
    _In_opt_ PTSP_CLIENT_CREDS Creds,
    _Out_ PSecBuffer ContextData)
{
    PSecPkgInfoW Info = NULL;
    PTSP_PACKED_CONTEXT Packed;
    PUCHAR Base;
    PWSTR Password = NULL;
    ULONG PasswordLength = 0;
    ULONG NameLength = 0;
    ULONG CommentLength = 0;
    ULONG Size;
    ULONG Offset;
    NTSTATUS Status;

    ContextData->pvBuffer = NULL;
    ContextData->cbBuffer = 0;

    Status = QueryContextAttributesW(&Context->Inner, SECPKG_ATTR_PACKAGE_INFO, &Info);
    if (Status != SEC_E_OK)
        return Status;
    if (Info == NULL)
        return SEC_E_INTERNAL_ERROR;

    if (Creds != NULL)
    {
        Status = TspProtectPassword(&Creds->Password, &Password, &PasswordLength);
        if (!NT_SUCCESS(Status))
        {
            FreeContextBuffer(Info);
            return Status;
        }
    }

    if (Info->Name != NULL)
        NameLength = (ULONG)wcslen(Info->Name) * sizeof(WCHAR);
    if (Info->Comment != NULL)
        CommentLength = (ULONG)wcslen(Info->Comment) * sizeof(WCHAR);

    Size = sizeof(*Packed) + NameLength + CommentLength + 2 * sizeof(WCHAR);
    if (Creds != NULL)
        Size += Creds->UserName.Length + Creds->DomainName.Length + PasswordLength;

    Base = TspLsaFunctions->AllocateLsaHeap(Size);
    if (Base == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }
    RtlZeroMemory(Base, Size);
    Packed = (PTSP_PACKED_CONTEXT)Base;
    Offset = sizeof(*Packed);

    if (Creds != NULL)
    {
        Packed->HasCredentials = TRUE;
        TspPackString(Base, &Offset, Creds->UserName.Buffer, Creds->UserName.Length, FALSE, &Packed->UserName);
        TspPackString(Base, &Offset, Creds->DomainName.Buffer, Creds->DomainName.Length, FALSE, &Packed->DomainName);
        TspPackString(Base, &Offset, Password, PasswordLength, FALSE, &Packed->Password);
    }

    Packed->PackageCapabilities = Info->fCapabilities;
    Packed->PackageVersion = Info->wVersion;
    Packed->PackageRpcId = Info->wRPCID;
    Packed->PackageMaxToken = Info->cbMaxToken;
    TspPackString(Base, &Offset, Info->Name, NameLength, TRUE, &Packed->PackageName);
    TspPackString(Base, &Offset, Info->Comment, CommentLength, TRUE, &Packed->PackageComment);

    Packed->Flags = Context->Flags;
    Packed->TrustErrorStatus = Context->Trust.dwErrorStatus;
    Packed->TrustInfoStatus = Context->Trust.dwInfoStatus;

    if (Creds != NULL)
    {
        Status = TspPackTokens(Context, Packed);
        if (!NT_SUCCESS(Status))
        {
            RtlSecureZeroMemory(Base, Size);
            TspLsaFunctions->FreeLsaHeap(Base);
            goto Quit;
        }
    }

    ContextData->BufferType = SECBUFFER_TOKEN;
    ContextData->pvBuffer = Base;
    ContextData->cbBuffer = Size;

Quit:
    FreeContextBuffer(Info);
    TspFreeSecret(Password, PasswordLength);
    return Status;
}


static
NTSTATUS
TspMapContext(
    _In_ PTSP_CONTEXT Context,
    _In_ PTSP_CLIENT_CREDS Creds,
    _Out_ PSecBuffer ContextData)
{
    return TspPackContext(Context, Creds, ContextData);
}


NTSTATUS
TspMapClientContext(
    _In_ PTSP_CONTEXT Context,
    _Out_ PSecBuffer ContextData)
{
    return TspPackContext(Context, NULL, ContextData);
}


/* CONTEXT *****************************************************************/

VOID
TspFreeContext(
    _In_ PTSP_CONTEXT Context)
{
    if (Context->HasInner)
        DeleteSecurityContext(&Context->Inner);
    if (Context->Credential != NULL)
        TspDereferenceCredential(Context->Credential);

    TspFreeSecret(Context->PublicKey, Context->PublicKeyLength);
    TspFree(Context->Target.Buffer);
    TspFreePrimaryCreds(Context->Saved);
    RtlSecureZeroMemory(Context, sizeof(*Context));
    TspFree(Context);
}


static
NTSTATUS
TspCreateContext(
    _In_ PTSP_CREDENTIAL Credential,
    _In_ PSecBuffer CertificateBlob,
    _Out_ PTSP_CONTEXT *NewContext)
{
    SECPKG_CALL_INFO CallInfo;
    PTSP_CONTEXT Context;
    NTSTATUS Status;

    *NewContext = NULL;

    if (!TspLsaFunctions->GetCallInfo(&CallInfo))
        return STATUS_NO_MEMORY;

    Context = TspAlloc(sizeof(*Context));
    if (Context == NULL)
        return STATUS_NO_MEMORY;

    Context->ProcessId = CallInfo.ProcessId;

    Status = TspGetPublicKey(CertificateBlob, &Context->PublicKey, &Context->PublicKeyLength);
    if (NT_SUCCESS(Status) && Context->PublicKeyLength < sizeof(ULONG))
        Status = SEC_E_UNKNOWN_CREDENTIALS;

    if (!NT_SUCCESS(Status))
    {
        TspFreeContext(Context);
        return Status;
    }

    TspReadParameters();

    InterlockedIncrement(&Credential->References);
    Context->Credential = Credential;
    *NewContext = Context;
    return STATUS_SUCCESS;
}


/* Checks pubKeyAuth and builds the server answer to it */
static
NTSTATUS
TspAnswerPublicKey(
    _In_ PTSP_CONTEXT Context,
    _In_ PTSP_REQUEST Request,
    _Out_ PTSP_BLOB Answer)
{
    PUCHAR Plain = NULL;
    ULONG PlainLength = 0;
    PUCHAR Reply;
    ULONG ReplyLength;
    NTSTATUS Status;

    Answer->Data = NULL;
    Answer->Length = 0;

    Status = TspDecrypt(&Context->Inner, &Request->PubKeyAuth, &Plain, &PlainLength);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Context->Version < 5)
    {
        /* Older clients send the key itself; the server returns it plus one */
        if (TspEncryptionOracle == 0)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto Quit;
        }

        if (PlainLength != Context->PublicKeyLength ||
            RtlCompareMemory(Plain, Context->PublicKey, PlainLength) != PlainLength)
        {
            Status = SEC_E_LOGON_DENIED;
            goto Quit;
        }

        if (Context->Version <= 1)
            (*(PULONG)Plain)++;
        else
            Plain[0]++;

        Reply = Plain;
        ReplyLength = PlainLength;
    }
    else
    {
        if (!(Request->Present & TSP_FIELD_CLIENT_NONCE) || Request->ClientNonce.Length != TSP_NONCE_SIZE)
        {
            Status = SEC_E_LOGON_DENIED;
            goto Quit;
        }

        RtlCopyMemory(Context->Nonce, Request->ClientNonce.Data, TSP_NONCE_SIZE);

        Status = TspSha256(TspClientToServer, Context->Nonce, Context->PublicKey,
                           Context->PublicKeyLength, Context->ClientHash);
        if (NT_SUCCESS(Status))
        {
            Status = TspSha256(TspServerToClient, Context->Nonce, Context->PublicKey,
                               Context->PublicKeyLength, Context->ServerHash);
        }
        if (!NT_SUCCESS(Status))
            goto Quit;

        if (PlainLength != TSP_HASH_SIZE ||
            RtlCompareMemory(Plain, Context->ClientHash, TSP_HASH_SIZE) != TSP_HASH_SIZE)
        {
            Status = SEC_E_LOGON_DENIED;
            goto Quit;
        }

        Reply = Context->ServerHash;
        ReplyLength = TSP_HASH_SIZE;
    }

    Status = TspEncrypt(&Context->Inner, Reply, ReplyLength, Answer);

Quit:
    TspFreeSecret(Plain, PlainLength);
    return Status;
}


/* LSA MODE ENTRY POINTS ***************************************************/

static
NTSTATUS
NTAPI
TspSpInitialize(
    _In_ ULONG_PTR PackageId,
    _In_ PSECPKG_PARAMETERS Parameters,
    _In_ PLSA_SECPKG_FUNCTION_TABLE FunctionTable)
{
    UNREFERENCED_PARAMETER(PackageId);
    UNREFERENCED_PARAMETER(Parameters);

    TspLsaFunctions = FunctionTable;
    TspInLsa = TRUE;
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
TspSpShutdown(VOID)
{
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
TspSpGetInfo(
    _Out_ PSecPkgInfoW PackageInfo)
{
    PackageInfo->fCapabilities = TSP_CAPABILITIES;
    PackageInfo->wVersion = 1;
    PackageInfo->wRPCID = TSP_RPC_ID;
    PackageInfo->cbMaxToken = TSP_MAX_TOKEN;
    PackageInfo->Name = (SEC_WCHAR*)TSP_PACKAGE_NAME;
    PackageInfo->Comment = (SEC_WCHAR*)TSP_PACKAGE_COMMENT;
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
TspSpAcquireCredentialsHandle(
    _In_opt_ PUNICODE_STRING PrincipalName,
    _In_ ULONG CredentialUseFlags,
    _In_opt_ PLUID LogonId,
    _In_opt_ PVOID AuthorizationData,
    _In_opt_ PVOID GetKeyFunction,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PLSA_SEC_HANDLE CredentialHandle,
    _Out_ PTimeStamp ExpirationTime)
{
    SECPKG_CLIENT_INFO ClientInfo;
    PTSP_CREDENTIAL Credential;
    PSEC_WINNT_AUTH_IDENTITY_EXW Identity = NULL;
    PWSTR Principal = NULL;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(GetKeyFunction);
    UNREFERENCED_PARAMETER(GetKeyArgument);

    *CredentialHandle = 0;

    Status = TspLsaFunctions->GetClientInfo(&ClientInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    if (LogonId != NULL && (LogonId->LowPart != 0 || LogonId->HighPart != 0))
    {
        if (!ClientInfo.HasTcbPrivilege)
            return STATUS_PRIVILEGE_NOT_HELD;
    }
    else
    {
        LogonId = &ClientInfo.LogonId;
    }

    Credential = TspAlloc(sizeof(*Credential));
    if (Credential == NULL)
        return STATUS_NO_MEMORY;

    Credential->References = 1;
    Credential->CredentialUse = CredentialUseFlags;
    Credential->LogonId = *LogonId;
    Credential->ProcessId = ClientInfo.ProcessID;

    Status = TspAcquireOutbound(Credential, AuthorizationData, &Identity);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (PrincipalName != NULL && PrincipalName->Length != 0)
    {
        Principal = TspAlloc(PrincipalName->Length + sizeof(WCHAR));
        if (Principal == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Quit;
        }
        RtlCopyMemory(Principal, PrincipalName->Buffer, PrincipalName->Length);
    }

    Status = TspLsaFunctions->ImpersonateClient();
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = AcquireCredentialsHandleW(Principal,
                                       (SEC_WCHAR*)NEGOSSP_NAME_W,
                                       CredentialUseFlags,
                                       NULL,
                                       Identity,
                                       NULL,
                                       NULL,
                                       &Credential->Inner,
                                       ExpirationTime);
    RevertToSelf();

    if (Status != SEC_E_OK)
    {
        Status = RtlGetLastNtStatus();
        if (NT_SUCCESS(Status))
            Status = SEC_E_INTERNAL_ERROR;
        goto Quit;
    }

    *CredentialHandle = (LSA_SEC_HANDLE)Credential;
    Credential = NULL;

Quit:
    TspFreeIdentity(Identity);
    TspFree(Principal);
    if (Credential != NULL)
        TspDereferenceCredential(Credential);
    return Status;
}


static
NTSTATUS
NTAPI
TspSpFreeCredentialsHandle(
    _In_ LSA_SEC_HANDLE CredentialHandle)
{
    PTSP_CREDENTIAL Credential = (PTSP_CREDENTIAL)CredentialHandle;

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    TspDereferenceCredential(Credential);
    return STATUS_SUCCESS;
}


/**
 * @brief One server step of CredSSP.
 *
 * Input holds the decrypted TSRequest and, on the first call, the server
 * certificate blob. The output token is the TSRequest to send back
 * before TLS protection. Once authInfo arrives the context is mapped and
 * carries the delegated credentials and the logon tokens.
 */
static
NTSTATUS
NTAPI
TspSpAcceptLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffers,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffers,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PTSP_CREDENTIAL Credential = (PTSP_CREDENTIAL)CredentialHandle;
    PTSP_CONTEXT Context = (PTSP_CONTEXT)ContextHandle;
    BOOLEAN NewContext = FALSE;
    PSecBuffer OutToken;
    PSecBuffer InToken;
    PSecBuffer Certificate;
    TSP_REQUEST Request;
    TSP_REQUEST Reply;
    TSP_DER_WRITER Encoded = {NULL, 0, 0, FALSE};
    TSP_BLOB PubKeyAnswer = {NULL, 0};
    TSP_CLIENT_CREDS Creds;
    SecBuffer InnerIn[TSP_MAX_NEGO_TOKENS];
    SecBuffer InnerOut;
    SecBufferDesc InnerInDesc;
    SecBufferDesc InnerOutDesc;
    TimeStamp InnerExpiry;
    PUCHAR AuthPlain = NULL;
    ULONG AuthPlainLength = 0;
    ULONG InnerAttributes = 0;
    ULONG CallFlags = 0;
    ULONG Index;
    PVOID Output;
    NTSTATUS Result = SEC_E_OK;
    NTSTATUS Status;

    *MappedContext = FALSE;
    *ContextAttributes = 0;
    RtlZeroMemory(&Creds, sizeof(Creds));
    RtlZeroMemory(&InnerOut, sizeof(InnerOut));

    if (OutputBuffers == NULL || InputBuffers == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Context == NULL)
    {
        Status = TspLsaFunctions->GetExtendedCallFlags(&CallFlags);
        if (!NT_SUCCESS(Status))
            return Status;
        if ((CallFlags & SECPKG_CALL_KERNEL_MODE) && !(CallFlags & SECPKG_CALL_ANSI))
            return SEC_E_LOGON_DENIED;
    }

    OutToken = TspFindToken(OutputBuffers, 0);
    if (OutToken != NULL)
    {
        Status = TspLsaFunctions->MapBuffer(OutToken, OutToken);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    InToken = TspFindToken(InputBuffers, 0);
    Certificate = TspFindToken(InputBuffers, 1);
    if (InToken != NULL)
    {
        Status = TspLsaFunctions->MapBuffer(InToken, InToken);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (Certificate != NULL)
    {
        Status = TspLsaFunctions->MapBuffer(Certificate, Certificate);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (OutToken == NULL || InToken == NULL || InToken->pvBuffer == NULL)
        return SEC_E_INVALID_TOKEN;

    if (!TspDecodeRequest(InToken->pvBuffer, InToken->cbBuffer, &Request))
        return STATUS_INVALID_PARAMETER;

    /* A request carrying an error code carries nothing else */
    if (Request.Present & TSP_FIELD_ERROR_CODE)
        return (Request.ErrorCode < 0) ? Request.ErrorCode : STATUS_INVALID_PARAMETER;

    if (Context != NULL)
    {
        if (Context->Done)
            return STATUS_INVALID_PARAMETER;

        if (Credential != NULL && Credential != Context->Credential)
        {
            Context->Done = TRUE;
            return SEC_E_WRONG_CREDENTIAL_HANDLE;
        }
    }
    else
    {
        if (Certificate == NULL || Credential == NULL)
            return SEC_E_INVALID_TOKEN;

        Status = TspCreateContext(Credential, Certificate, &Context);
        if (!NT_SUCCESS(Status))
            return Status;
        NewContext = TRUE;
    }

    /* The version of the first request holds for the whole exchange */
    if (Context->Version == 0)
        Context->Version = Request.Version;
    if (Context->Version == 0 || Context->Version != Request.Version)
    {
        Status = SEC_E_INVALID_TOKEN;
        goto Fail;
    }

    Status = STATUS_SUCCESS;
    if (TspEncryptionOracle == 0 && Context->Version < 5)
    {
        Status = STATUS_NOT_SUPPORTED;
    }
    else if (Request.TokenCount != 0)
    {
        for (Index = 0; Index < Request.TokenCount; Index++)
        {
            InnerIn[Index].BufferType = SECBUFFER_TOKEN;
            InnerIn[Index].cbBuffer = Request.Tokens[Index].Length;
            InnerIn[Index].pvBuffer = Request.Tokens[Index].Data;
        }
        InnerInDesc.ulVersion = SECBUFFER_VERSION;
        InnerInDesc.cBuffers = Request.TokenCount;
        InnerInDesc.pBuffers = InnerIn;

        InnerOut.BufferType = SECBUFFER_TOKEN;
        InnerOutDesc.ulVersion = SECBUFFER_VERSION;
        InnerOutDesc.cBuffers = 1;
        InnerOutDesc.pBuffers = &InnerOut;

        Result = AcceptSecurityContext(&Context->Credential->Inner,
                                       Context->HasInner ? &Context->Inner : NULL,
                                       &InnerInDesc,
                                       ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_CONFIDENTIALITY | ASC_REQ_MUTUAL_AUTH,
                                       TargetDataRep,
                                       &Context->Inner,
                                       &InnerOutDesc,
                                       &InnerAttributes,
                                       &InnerExpiry);

        if (Result == SEC_I_COMPLETE_NEEDED || Result == SEC_I_COMPLETE_AND_CONTINUE)
        {
            Context->HasInner = TRUE;
            Status = CompleteAuthToken(&Context->Inner, &InnerOutDesc);
            if (!NT_SUCCESS(Status))
            {
                Result = Status;
                goto Fail;
            }
            Result = (Result == SEC_I_COMPLETE_AND_CONTINUE) ? SEC_I_CONTINUE_NEEDED : SEC_E_OK;
        }
        else if (Result >= 0)
        {
            Context->HasInner = TRUE;
        }
        else
        {
            /* The NTSTATUS behind the failure goes to the client as errorCode */
            Status = RtlGetLastNtStatus();
            if (NT_SUCCESS(Status))
                Status = Result;

            if (Context->Version <= 2 || Context->Version == 5)
                goto Fail;

            Context->Done = TRUE;
            Request.Present &= ~TSP_FIELD_PUB_KEY_AUTH;
        }
    }

    if (Request.Present & TSP_FIELD_PUB_KEY_AUTH)
    {
        Status = TspAnswerPublicKey(Context, &Request, &PubKeyAnswer);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    /* Build the answer; the version alone does not make one */
    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.Version = TSP_PROTOCOL_VERSION;
    if (InnerOut.pvBuffer != NULL && InnerOut.cbBuffer != 0)
    {
        Reply.Present |= TSP_FIELD_NEGO_TOKENS;
        Reply.Tokens[0].Data = InnerOut.pvBuffer;
        Reply.Tokens[0].Length = InnerOut.cbBuffer;
        Reply.TokenCount = 1;
    }
    if (PubKeyAnswer.Data != NULL)
    {
        Reply.Present |= TSP_FIELD_PUB_KEY_AUTH;
        Reply.PubKeyAuth = PubKeyAnswer;
    }
    if (!NT_SUCCESS(Status))
    {
        Reply.Present |= TSP_FIELD_ERROR_CODE;
        Reply.ErrorCode = Status;
    }

    if (Reply.Present != 0)
    {
        if (!TspEncodeRequest(&Reply, &Encoded))
        {
            Status = STATUS_UNSUCCESSFUL;
            goto Fail;
        }

        if (ContextRequirements & ASC_REQ_ALLOCATE_MEMORY)
        {
            Output = TspLsaFunctions->AllocateLsaHeap(Encoded.Length);
            if (Output == NULL)
            {
                Status = STATUS_UNSUCCESSFUL;
                goto Fail;
            }
            RtlCopyMemory(Output, Encoded.Data, Encoded.Length);
            OutToken->pvBuffer = Output;
            OutToken->cbBuffer = Encoded.Length;
            *ContextAttributes |= ASC_RET_ALLOCATED_MEMORY;
        }
        else
        {
            if (OutToken->pvBuffer == NULL || OutToken->cbBuffer < Encoded.Length)
            {
                OutToken->cbBuffer = Encoded.Length;
                Status = STATUS_BUFFER_TOO_SMALL;
                goto Fail;
            }
            RtlCopyMemory(OutToken->pvBuffer, Encoded.Data, Encoded.Length);
            OutToken->cbBuffer = Encoded.Length;
        }
    }
    else
    {
        OutToken->cbBuffer = 0;
    }

    if (InnerAttributes & ASC_RET_MUTUAL_AUTH)
        *ContextAttributes |= ASC_RET_MUTUAL_AUTH;

    if (Request.Present & TSP_FIELD_AUTH_INFO)
    {
        Status = TspDecrypt(&Context->Inner, &Request.AuthInfo, &AuthPlain, &AuthPlainLength);
        if (NT_SUCCESS(Status))
            Status = TspParseClientCreds(Context, AuthPlain, AuthPlainLength, &Creds);
        if (!NT_SUCCESS(Status))
            goto Fail;

        /* A failed mapping leaves the context unmapped, the exchange still ends */
        Status = TspMapContext(Context, &Creds, ContextData);
        if (NT_SUCCESS(Status))
            *MappedContext = TRUE;
        else
            ERR("Mapping the context failed (0x%08lx)\n", Status);

        TspFreeClientCreds(&Creds);
        Context->Done = TRUE;
    }
    else
    {
        Result = SEC_I_CONTINUE_NEEDED;
    }

    *NewContextHandle = (LSA_SEC_HANDLE)Context;
    ((PLARGE_INTEGER)ExpirationTime)->QuadPart = TSP_NEVER_EXPIRES;
    Status = Result;
    goto Quit;

Fail:
    if (NewContext)
        TspFreeContext(Context);
    else
        Context->Done = TRUE;

Quit:
    if (InnerOut.pvBuffer != NULL)
        FreeContextBuffer(InnerOut.pvBuffer);
    TspFreeSecret(PubKeyAnswer.Data, PubKeyAnswer.Length);
    TspFreeSecret(AuthPlain, AuthPlainLength);
    TspFreeWriter(&Encoded);
    return Status;
}


static
NTSTATUS
NTAPI
TspSpDeleteContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PTSP_CONTEXT Context = (PTSP_CONTEXT)ContextHandle;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    TspFreeContext(Context);
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
TspSpQueryLsaModeAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    PSecPkgContext_Sizes Sizes;
    PSecPkgContext_Lifespan Lifespan;

    if (ContextHandle == 0)
        return SEC_E_INVALID_HANDLE;

    switch (ContextAttribute)
    {
        case SECPKG_ATTR_SIZES:
            Sizes = Buffer;
            RtlZeroMemory(Sizes, sizeof(*Sizes));
            Sizes->cbMaxToken = TSP_MAX_TOKEN;
            return STATUS_SUCCESS;

        case SECPKG_ATTR_LIFESPAN:
            Lifespan = Buffer;
            ((PLARGE_INTEGER)&Lifespan->tsExpiry)->QuadPart = TSP_NEVER_EXPIRES;
            return STATUS_SUCCESS;

        default:
            return SEC_E_UNSUPPORTED_FUNCTION;
    }
}


static
VOID
NTAPI
TspLogonTerminated(
    _In_ PLUID LogonId)
{
    TspForgetDefaultCreds(LogonId);
}


static SECPKG_FUNCTION_TABLE TspLsaFunctionTable =
{
    .LogonTerminated = TspLogonTerminated,
    .Initialize = TspSpInitialize,
    .Shutdown = TspSpShutdown,
    .GetInfo = TspSpGetInfo,
    .SpAcquireCredentialsHandle = TspSpAcquireCredentialsHandle,
    .FreeCredentialsHandle = TspSpFreeCredentialsHandle,
    .InitLsaModeContext = TspSpInitLsaModeContext,
    .AcceptCredentials = TspSpAcceptCredentials,
    .AcceptLsaModeContext = TspSpAcceptLsaModeContext,
    .DeleteContext = TspSpDeleteContext,
    .SpQueryContextAttributes = TspSpQueryLsaModeAttributes,
};


NTSTATUS
NTAPI
SpLsaModeInitialize(
    _In_ ULONG LsaVersion,
    _Out_ PULONG PackageVersion,
    _Out_ PSECPKG_FUNCTION_TABLE *ppTables,
    _Out_ PULONG pcTables)
{
    UNREFERENCED_PARAMETER(LsaVersion);

    TspReadParameters();
    TspWatchParameters();

    *PackageVersion = SECPKG_INTERFACE_VERSION_3;
    *ppTables = &TspLsaFunctionTable;
    *pcTables = 1;
    return STATUS_SUCCESS;
}
