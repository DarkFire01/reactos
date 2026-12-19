/*
 * PROJECT:     ReactOS TS Service Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LSA mode client side of CredSSP (MS-CSSP 3.1.5) and default credentials
 */

#include "tspkg.h"

WINE_DEFAULT_DEBUG_CHANNEL(tspkg);

/* Requirements the inner Negotiate context is always started with */
#define TSP_INNER_REQUIREMENTS  (ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_USE_SESSION_KEY | \
                                 ISC_REQ_CONFIDENTIALITY | ISC_REQ_MUTUAL_AUTH)

/* Primary credential flags that carry a password SpAcceptCredentials can keep */
#define TSP_PRIMARY_PASSWORD    0x00000001
#define TSP_PRIMARY_ALT_SECRET  0x00000200
#define TSP_PRIMARY_PROTECTED   0x00000800

/* SSL policy checks skipped on the first pass (the SECURITY_FLAG_IGNORE_* values) */
#define TSP_SSL_IGNORE_UNKNOWN_CA   0x00000100
#define TSP_SSL_IGNORE_CN_INVALID   0x00001000

/* Every revocation unknown policy flag */
#define TSP_IGNORE_REV_UNKNOWN  (CERT_CHAIN_POLICY_IGNORE_END_REV_UNKNOWN_FLAG | \
                                 CERT_CHAIN_POLICY_IGNORE_CTL_SIGNER_REV_UNKNOWN_FLAG | \
                                 CERT_CHAIN_POLICY_IGNORE_CA_REV_UNKNOWN_FLAG | \
                                 CERT_CHAIN_POLICY_IGNORE_ROOT_REV_UNKNOWN_FLAG)

/* Default credentials, one entry per logon session */
typedef struct _TSP_DEFAULT_ENTRY
{
    LIST_ENTRY Entry;
    LUID LogonId;
    PTSP_PRIMARY_CREDS Creds;
} TSP_DEFAULT_ENTRY, *PTSP_DEFAULT_ENTRY;

static LIST_ENTRY TspDefaultList = {&TspDefaultList, &TspDefaultList};
static RTL_CRITICAL_SECTION TspDefaultLock;
static LONG TspDefaultLockReady;


/* PRIMARY CREDENTIALS *****************************************************/

static
VOID
TspProtect(
    _Inout_ PUNICODE_STRING Password)
{
    if (Password->Buffer != NULL && Password->MaximumLength != 0 &&
        TspLsaFunctions != NULL && TspLsaFunctions->LsaProtectMemory != NULL)
    {
        TspLsaFunctions->LsaProtectMemory(Password->Buffer, Password->MaximumLength);
    }
}


static
VOID
TspUnprotect(
    _Inout_ PUNICODE_STRING Password)
{
    if (Password->Buffer != NULL && Password->MaximumLength != 0 &&
        TspLsaFunctions != NULL && TspLsaFunctions->LsaUnprotectMemory != NULL)
    {
        TspLsaFunctions->LsaUnprotectMemory(Password->Buffer, Password->MaximumLength);
    }
}


static
NTSTATUS
TspCopyString(
    _Out_ PUNICODE_STRING Target,
    _In_reads_bytes_opt_(Length) PCWSTR Source,
    _In_ USHORT Length,
    _In_ USHORT Alignment)
{
    USHORT Size;

    RtlZeroMemory(Target, sizeof(*Target));
    if (Source == NULL)
        return STATUS_SUCCESS;

    if (Length > UNICODE_STRING_MAX_BYTES - Alignment)
        return STATUS_NAME_TOO_LONG;

    /* Room for a terminator, then rounded up for the memory protection */
    Size = Length + sizeof(WCHAR);
    if (Alignment > 1 && (Size % Alignment) != 0)
        Size += Alignment - (Size % Alignment);

    Target->Buffer = TspAlloc(Size);
    if (Target->Buffer == NULL)
        return STATUS_NO_MEMORY;

    RtlCopyMemory(Target->Buffer, Source, Length);
    Target->Length = Length;
    Target->MaximumLength = Size;
    return STATUS_SUCCESS;
}


VOID
TspFreePrimaryCreds(
    _In_opt_ PTSP_PRIMARY_CREDS Creds)
{
    if (Creds == NULL)
        return;

    TspFreeSecret(Creds->DomainName.Buffer, Creds->DomainName.MaximumLength);
    TspFreeSecret(Creds->UserName.Buffer, Creds->UserName.MaximumLength);
    TspFreeSecret(Creds->Password.Buffer, Creds->Password.MaximumLength);
    RtlSecureZeroMemory(Creds, sizeof(*Creds));
    TspFree(Creds);
}


/**
 * @brief Builds password credentials. The password is stored protected.
 */
static
NTSTATUS
TspCreatePrimaryCreds(
    _In_opt_ PCUNICODE_STRING DomainName,
    _In_opt_ PCUNICODE_STRING UserName,
    _In_opt_ PCUNICODE_STRING Password,
    _Out_ PTSP_PRIMARY_CREDS *Creds)
{
    PTSP_PRIMARY_CREDS New;
    NTSTATUS Status;

    *Creds = NULL;

    New = TspAlloc(sizeof(*New));
    if (New == NULL)
        return STATUS_NO_MEMORY;

    New->CredType = TSP_CRED_PASSWORD;

    Status = TspCopyString(&New->DomainName,
                           DomainName ? DomainName->Buffer : NULL,
                           DomainName ? DomainName->Length : 0,
                           1);
    if (NT_SUCCESS(Status))
    {
        Status = TspCopyString(&New->UserName,
                               UserName ? UserName->Buffer : NULL,
                               UserName ? UserName->Length : 0,
                               1);
    }
    if (NT_SUCCESS(Status))
    {
        Status = TspCopyString(&New->Password,
                               Password ? Password->Buffer : NULL,
                               Password ? Password->Length : 0,
                               8);
    }

    if (!NT_SUCCESS(Status))
    {
        TspFreePrimaryCreds(New);
        return Status;
    }

    TspProtect(&New->Password);
    *Creds = New;
    return STATUS_SUCCESS;
}


/* Copies credentials; the copy holds the password in the clear when Clear is set */
static
NTSTATUS
TspDuplicatePrimaryCreds(
    _In_ PTSP_PRIMARY_CREDS Source,
    _In_ BOOLEAN Clear,
    _Out_ PTSP_PRIMARY_CREDS *Copy)
{
    UNICODE_STRING Password;
    NTSTATUS Status;

    *Copy = NULL;

    Password = Source->Password;
    Password.Buffer = NULL;
    if (Source->Password.Buffer != NULL)
    {
        Password.Buffer = TspAlloc(Source->Password.MaximumLength);
        if (Password.Buffer == NULL)
            return STATUS_NO_MEMORY;

        RtlCopyMemory(Password.Buffer, Source->Password.Buffer, Source->Password.MaximumLength);
        TspUnprotect(&Password);
    }

    Status = TspCreatePrimaryCreds(&Source->DomainName, &Source->UserName, &Password, Copy);
    TspFreeSecret(Password.Buffer, Password.MaximumLength);

    if (NT_SUCCESS(Status))
    {
        (*Copy)->CredType = Source->CredType;
        if (Clear)
            TspUnprotect(&(*Copy)->Password);
    }

    return Status;
}


/* DEFAULT CREDENTIALS *****************************************************/

static
VOID
TspLockDefaults(VOID)
{
    if (InterlockedCompareExchange(&TspDefaultLockReady, 1, 0) == 0)
    {
        RtlInitializeCriticalSection(&TspDefaultLock);
        InterlockedExchange(&TspDefaultLockReady, 2);
    }

    while (TspDefaultLockReady != 2)
        YieldProcessor();

    RtlEnterCriticalSection(&TspDefaultLock);
}


static
VOID
TspUnlockDefaults(VOID)
{
    RtlLeaveCriticalSection(&TspDefaultLock);
}


static
PTSP_DEFAULT_ENTRY
TspFindDefaults(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY Link;
    PTSP_DEFAULT_ENTRY Entry;

    for (Link = TspDefaultList.Flink; Link != &TspDefaultList; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, TSP_DEFAULT_ENTRY, Entry);
        if (RtlEqualLuid(&Entry->LogonId, LogonId))
            return Entry;
    }

    return NULL;
}


static
NTSTATUS
TspLocateDefaultCreds(
    _In_ PLUID LogonId,
    _Out_ PTSP_PRIMARY_CREDS *Creds)
{
    PTSP_DEFAULT_ENTRY Entry;
    NTSTATUS Status = STATUS_NOT_FOUND;

    *Creds = NULL;

    TspLockDefaults();
    Entry = TspFindDefaults(LogonId);
    if (Entry != NULL)
        Status = TspDuplicatePrimaryCreds(Entry->Creds, FALSE, Creds);
    TspUnlockDefaults();

    return Status;
}


/**
 * @brief Keeps the password of a new logon session for later default delegation.
 *
 * The system sessions are skipped, and so are logons whose credentials the
 * AllowDefaultCredentials policy could never send anywhere.
 */
NTSTATUS
NTAPI
TspSpAcceptCredentials(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PUNICODE_STRING AccountName,
    _In_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _In_opt_ PSECPKG_SUPPLEMENTAL_CRED SupplementalCredentials)
{
    LUID SystemLuid = SYSTEM_LUID;
    LUID LocalServiceLuid = LOCALSERVICE_LUID;
    LUID NetworkServiceLuid = NETWORKSERVICE_LUID;
    PTSP_DEFAULT_ENTRY Entry;
    PTSP_PRIMARY_CREDS Creds;
    ULONG Secret;
    BOOLEAN Allowed;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(LogonType);
    UNREFERENCED_PARAMETER(AccountName);
    UNREFERENCED_PARAMETER(SupplementalCredentials);

    if (PrimaryCredentials == NULL)
        return STATUS_SUCCESS;

    if (RtlEqualLuid(&PrimaryCredentials->LogonId, &SystemLuid) ||
        RtlEqualLuid(&PrimaryCredentials->LogonId, &LocalServiceLuid) ||
        RtlEqualLuid(&PrimaryCredentials->LogonId, &NetworkServiceLuid))
    {
        return STATUS_SUCCESS;
    }

    /* Exactly one kind of secret, and not a protected user */
    Secret = PrimaryCredentials->Flags & (TSP_PRIMARY_PASSWORD | TSP_PRIMARY_ALT_SECRET);
    if (Secret == 0 || (Secret & (Secret - 1)) != 0)
        return STATUS_SUCCESS;
    if (PrimaryCredentials->Flags & TSP_PRIMARY_PROTECTED)
        return STATUS_SUCCESS;
    if (!(Secret & TSP_PRIMARY_PASSWORD))
        return STATUS_SUCCESS;

    /* Policy read errors come back as Win32 based NTSTATUS codes */
    Status = TspDefaultCredsAllowed(&Allowed);
    if (!NT_SUCCESS(Status))
        return (HRESULT_CODE(Status) != 0) ? (NTSTATUS)(0xC0070000 | HRESULT_CODE(Status)) : STATUS_SUCCESS;
    if (!Allowed)
    {
        TRACE("Default credentials are not kept for %wZ\n", &PrimaryCredentials->DownlevelName);
        return STATUS_SUCCESS;
    }

    Status = TspCreatePrimaryCreds(&PrimaryCredentials->DomainName,
                                   &PrimaryCredentials->DownlevelName,
                                   &PrimaryCredentials->Password,
                                   &Creds);
    if (!NT_SUCCESS(Status))
        return Status;

    TspLockDefaults();
    Entry = TspFindDefaults(&PrimaryCredentials->LogonId);
    if (Entry != NULL)
    {
        /* A password change for the same session */
        TspFreePrimaryCreds(Entry->Creds);
        Entry->Creds = Creds;
        Creds = NULL;
    }
    else
    {
        Entry = TspAlloc(sizeof(*Entry));
        if (Entry == NULL)
        {
            Status = STATUS_NO_MEMORY;
        }
        else
        {
            Entry->LogonId = PrimaryCredentials->LogonId;
            Entry->Creds = Creds;
            Creds = NULL;
            InsertTailList(&TspDefaultList, &Entry->Entry);
        }
    }
    TspUnlockDefaults();

    TspFreePrimaryCreds(Creds);
    return Status;
}


VOID
TspForgetDefaultCreds(
    _In_ PLUID LogonId)
{
    PTSP_DEFAULT_ENTRY Entry;

    TspLockDefaults();
    Entry = TspFindDefaults(LogonId);
    if (Entry != NULL)
        RemoveEntryList(&Entry->Entry);
    TspUnlockDefaults();

    if (Entry != NULL)
    {
        TspFreePrimaryCreds(Entry->Creds);
        TspFree(Entry);
    }
}


/* SUPPLIED CREDENTIALS ****************************************************/

/* Copies a counted string out of the caller; ANSI strings are converted */
static
NTSTATUS
TspCopyClientString(
    _In_opt_ PVOID ClientAddress,
    _In_ ULONG Characters,
    _In_ BOOLEAN Ansi,
    _Out_ PUNICODE_STRING String)
{
    ANSI_STRING AnsiString;
    UNICODE_STRING Converted;
    PUCHAR Raw;
    ULONG Bytes;
    NTSTATUS Status;

    RtlZeroMemory(String, sizeof(*String));

    if (ClientAddress == NULL || Characters == 0)
        return STATUS_SUCCESS;

    Bytes = Ansi ? Characters : Characters * sizeof(WCHAR);
    if (Bytes > 0xFFFE || Bytes < Characters)
        return STATUS_INVALID_PARAMETER;

    Raw = TspAlloc(Bytes + sizeof(WCHAR));
    if (Raw == NULL)
        return STATUS_NO_MEMORY;

    Status = TspLsaFunctions->CopyFromClientBuffer(NULL, Bytes, Raw, ClientAddress);
    if (!NT_SUCCESS(Status))
    {
        TspFreeSecret(Raw, Bytes + sizeof(WCHAR));
        return Status;
    }

    if (!Ansi)
    {
        String->Buffer = (PWSTR)Raw;
        String->Length = (USHORT)Bytes;
        String->MaximumLength = (USHORT)(Bytes + sizeof(WCHAR));
        return STATUS_SUCCESS;
    }

    AnsiString.Buffer = (PCHAR)Raw;
    AnsiString.Length = (USHORT)Bytes;
    AnsiString.MaximumLength = (USHORT)Bytes;
    Status = RtlAnsiStringToUnicodeString(&Converted, &AnsiString, TRUE);
    TspFreeSecret(Raw, Bytes + sizeof(WCHAR));
    if (!NT_SUCCESS(Status))
        return Status;

    Status = TspCopyString(String, Converted.Buffer, Converted.Length, 1);
    RtlSecureZeroMemory(Converted.Buffer, Converted.MaximumLength);
    RtlFreeUnicodeString(&Converted);
    return Status;
}


static
VOID
TspFreeString(
    _Inout_ PUNICODE_STRING String)
{
    TspFreeSecret(String->Buffer, String->MaximumLength);
    RtlZeroMemory(String, sizeof(*String));
}


/* KERB_INTERACTIVE_LOGON with buffers relative to its start */
static
NTSTATUS
TspCaptureInteractiveLogon(
    _In_ PVOID ClientBuffer,
    _Out_ PUNICODE_STRING Domain,
    _Out_ PUNICODE_STRING User,
    _Out_ PUNICODE_STRING Password)
{
    KERB_INTERACTIVE_LOGON Logon;
    PUNICODE_STRING Fields[3];
    PUNICODE_STRING Targets[3];
    ULONG Index;
    NTSTATUS Status;

    Status = TspLsaFunctions->CopyFromClientBuffer(NULL, sizeof(Logon), &Logon, ClientBuffer);
    if (!NT_SUCCESS(Status))
        return Status;

    Fields[0] = &Logon.LogonDomainName;
    Fields[1] = &Logon.UserName;
    Fields[2] = &Logon.Password;
    Targets[0] = Domain;
    Targets[1] = User;
    Targets[2] = Password;

    for (Index = 0; Index < ARRAYSIZE(Fields); Index++)
    {
        if (Fields[Index]->Length & 1)
            return STATUS_INVALID_PARAMETER;
    }

    for (Index = 0; Index < ARRAYSIZE(Fields); Index++)
    {
        PVOID Address = NULL;

        if (Fields[Index]->Length != 0)
            Address = (PUCHAR)ClientBuffer + (ULONG_PTR)Fields[Index]->Buffer;

        Status = TspCopyClientString(Address, Fields[Index]->Length / sizeof(WCHAR), FALSE, Targets[Index]);
        if (!NT_SUCCESS(Status))
            break;
    }

    RtlSecureZeroMemory(&Logon, sizeof(Logon));
    return Status;
}


/* SEC_WINNT_AUTH_IDENTITY in either of its layouts */
static
NTSTATUS
TspCaptureIdentity(
    _In_ PVOID ClientBuffer,
    _Out_ PUNICODE_STRING Domain,
    _Out_ PUNICODE_STRING User,
    _Out_ PUNICODE_STRING Password)
{
    SEC_WINNT_AUTH_IDENTITY_EXW Extended;
    SEC_WINNT_AUTH_IDENTITY_W Plain;
    BOOLEAN Ansi;
    NTSTATUS Status;

    Status = TspLsaFunctions->CopyFromClientBuffer(NULL, sizeof(Extended), &Extended, ClientBuffer);
    if (!NT_SUCCESS(Status) || Extended.Version != SEC_WINNT_AUTH_IDENTITY_VERSION)
    {
        Status = TspLsaFunctions->CopyFromClientBuffer(NULL, sizeof(Plain), &Plain, ClientBuffer);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    else
    {
        if (Extended.Length < sizeof(Extended))
            return STATUS_INVALID_PARAMETER;

        Plain.User = Extended.User;
        Plain.UserLength = Extended.UserLength;
        Plain.Domain = Extended.Domain;
        Plain.DomainLength = Extended.DomainLength;
        Plain.Password = Extended.Password;
        Plain.PasswordLength = Extended.PasswordLength;
        Plain.Flags = Extended.Flags;
    }

    if (Plain.Flags & SEC_WINNT_AUTH_IDENTITY_UNICODE)
        Ansi = FALSE;
    else if (Plain.Flags & SEC_WINNT_AUTH_IDENTITY_ANSI)
        Ansi = TRUE;
    else
        return SEC_E_UNKNOWN_CREDENTIALS;

    Status = TspCopyClientString(Plain.Domain, Plain.DomainLength, Ansi, Domain);
    if (NT_SUCCESS(Status))
        Status = TspCopyClientString(Plain.User, Plain.UserLength, Ansi, User);
    if (NT_SUCCESS(Status))
        Status = TspCopyClientString(Plain.Password, Plain.PasswordLength, Ansi, Password);

    RtlSecureZeroMemory(&Plain, sizeof(Plain));
    return Status;
}


/**
 * @brief Reads explicit credentials handed to AcquireCredentialsHandle.
 *
 * A CREDSSP_CRED_EX wraps the real credentials and adds flags. Smart card
 * logons and the combined submit buffers are not taken here.
 */
static
NTSTATUS
TspCaptureSuppliedCreds(
    _In_ PVOID AuthorizationData,
    _Out_ PTSP_PRIMARY_CREDS *Creds,
    _Out_ PULONG Flags)
{
    CREDSSP_CRED_EX Wrapper;
    UNICODE_STRING Domain = {0, 0, NULL};
    UNICODE_STRING User = {0, 0, NULL};
    UNICODE_STRING Password = {0, 0, NULL};
    PVOID Data = AuthorizationData;
    ULONG Type;
    NTSTATUS Status;

    *Creds = NULL;
    *Flags = 0;

    Status = TspLsaFunctions->CopyFromClientBuffer(NULL, sizeof(Type), &Type, Data);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Type == CredsspCredEx)
    {
        Status = TspLsaFunctions->CopyFromClientBuffer(NULL, sizeof(Wrapper), &Wrapper, Data);
        if (!NT_SUCCESS(Status))
            return Status;

        *Flags = Wrapper.Flags;
        Data = Wrapper.Cred.pSpnegoCred;
        if (Data == NULL)
            return STATUS_SUCCESS;

        Status = TspLsaFunctions->CopyFromClientBuffer(NULL, sizeof(Type), &Type, Data);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    switch (Type)
    {
        case CredsspSubmitBufferBoth:
        case CredsspSubmitBufferBothOld:
        case CredsspCredEx:
            return STATUS_INVALID_PARAMETER;

        case CredsspPasswordCreds:
            Status = TspCaptureInteractiveLogon(Data, &Domain, &User, &Password);
            break;

        case CredsspCertificateCreds:
            WARN("Smart card credentials are not supported\n");
            return STATUS_NOT_SUPPORTED;

        default:
            Status = TspCaptureIdentity(Data, &Domain, &User, &Password);
            break;
    }

    if (NT_SUCCESS(Status))
        Status = TspCreatePrimaryCreds(&Domain, &User, &Password, Creds);

    TspFreeString(&Domain);
    TspFreeString(&User);
    TspFreeString(&Password);
    return Status;
}


VOID
TspFreeIdentity(
    _In_opt_ PSEC_WINNT_AUTH_IDENTITY_EXW Identity)
{
    if (Identity == NULL)
        return;

    RtlSecureZeroMemory(Identity, sizeof(*Identity) +
                                  (Identity->UserLength + Identity->DomainLength +
                                   Identity->PasswordLength + 3) * sizeof(WCHAR));
    TspFree(Identity);
}


/* An identity for the inner Negotiate credential, in one block */
static
NTSTATUS
TspBuildIdentity(
    _In_ PTSP_PRIMARY_CREDS Creds,
    _Out_ PSEC_WINNT_AUTH_IDENTITY_EXW *Identity)
{
    PTSP_PRIMARY_CREDS Clear;
    PSEC_WINNT_AUTH_IDENTITY_EXW New;
    PWSTR Cursor;
    ULONG Size;
    NTSTATUS Status;

    *Identity = NULL;

    Status = TspDuplicatePrimaryCreds(Creds, TRUE, &Clear);
    if (!NT_SUCCESS(Status))
        return Status;

    Size = sizeof(*New) + Clear->UserName.Length + Clear->DomainName.Length +
           Clear->Password.Length + 3 * sizeof(WCHAR);

    New = TspAlloc(Size);
    if (New == NULL)
    {
        TspFreePrimaryCreds(Clear);
        return STATUS_NO_MEMORY;
    }

    New->Version = SEC_WINNT_AUTH_IDENTITY_VERSION;
    New->Length = sizeof(*New);
    New->Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;

    Cursor = (PWSTR)(New + 1);
    New->User = (PUSHORT)Cursor;
    New->UserLength = Clear->UserName.Length / sizeof(WCHAR);
    RtlCopyMemory(Cursor, Clear->UserName.Buffer, Clear->UserName.Length);
    Cursor += New->UserLength + 1;

    New->Domain = (PUSHORT)Cursor;
    New->DomainLength = Clear->DomainName.Length / sizeof(WCHAR);
    RtlCopyMemory(Cursor, Clear->DomainName.Buffer, Clear->DomainName.Length);
    Cursor += New->DomainLength + 1;

    New->Password = (PUSHORT)Cursor;
    New->PasswordLength = Clear->Password.Length / sizeof(WCHAR);
    RtlCopyMemory(Cursor, Clear->Password.Buffer, Clear->Password.Length);

    TspFreePrimaryCreds(Clear);
    *Identity = New;
    return STATUS_SUCCESS;
}


/**
 * @brief Collects the credentials an outbound TSSSP credential will delegate.
 *
 * Supplied credentials win. Without them the logon session's default
 * credentials are looked up. Identity receives what the inner Negotiate
 * credential is acquired with, or NULL.
 */
NTSTATUS
TspAcquireOutbound(
    _In_ PTSP_CREDENTIAL Credential,
    _In_opt_ PVOID AuthorizationData,
    _Out_ PSEC_WINNT_AUTH_IDENTITY_EXW *Identity)
{
    NTSTATUS Status;

    *Identity = NULL;

    if (AuthorizationData != NULL)
    {
        Status = TspCaptureSuppliedCreds(AuthorizationData,
                                         &Credential->Supplied,
                                         &Credential->SuppliedFlags);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if ((Credential->CredentialUse & SECPKG_CRED_OUTBOUND) && Credential->Supplied == NULL)
        TspLocateDefaultCreds(&Credential->LogonId, &Credential->Default);

    if (Credential->Supplied != NULL)
        return TspBuildIdentity(Credential->Supplied, Identity);

    /* The local NTLM package keeps no session secrets, so defaults go in explicitly */
    if (Credential->Default != NULL)
        return TspBuildIdentity(Credential->Default, Identity);

    return STATUS_SUCCESS;
}


/* SERVER CERTIFICATE ******************************************************/

/* The chain credssp.dll passes in is a run of {length, encoded certificate} */
static
NTSTATUS
TspCertificateFromChain(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PCCERT_CONTEXT *Certificate)
{
    HCERTSTORE Store;
    PCCERT_CONTEXT Added = NULL;
    ULONG Size;
    NTSTATUS Status = STATUS_SUCCESS;

    *Certificate = NULL;

    Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    if (Store == NULL)
        return STATUS_NO_MEMORY;

    for (;;)
    {
        if (Length < sizeof(ULONG))
        {
            Status = SEC_E_INVALID_TOKEN;
            break;
        }

        RtlCopyMemory(&Size, Data, sizeof(Size));
        Data += sizeof(Size);
        Length -= sizeof(Size);
        if (Size > Length)
        {
            Status = SEC_E_INVALID_TOKEN;
            break;
        }

        if (!CertAddEncodedCertificateToStore(Store,
                                              X509_ASN_ENCODING,
                                              Data,
                                              Size,
                                              CERT_STORE_ADD_REPLACE_EXISTING,
                                              &Added))
        {
            Status = SEC_E_CERT_UNKNOWN;
            break;
        }

        /* The server certificate comes first, the rest only feeds the chain */
        if (*Certificate == NULL)
            *Certificate = Added;
        else
            CertFreeCertificateContext(Added);
        Added = NULL;

        Data += Size;
        Length -= Size;
        if (Length == 0)
            break;
    }

    CertCloseStore(Store, 0);

    if (!NT_SUCCESS(Status) && *Certificate != NULL)
    {
        CertFreeCertificateContext(*Certificate);
        *Certificate = NULL;
    }

    return Status;
}


static
NTSTATUS
TspMapPolicyError(
    _In_ DWORD Error)
{
    switch (Error)
    {
        case CRYPT_E_REVOKED:
        case CERT_E_REVOKED:
            return CRYPT_E_REVOKED;

        case CRYPT_E_REVOCATION_OFFLINE:
            return CRYPT_E_REVOCATION_OFFLINE;

        case CERT_E_EXPIRED:
        case CERT_E_VALIDITYPERIODNESTING:
            return SEC_E_CERT_EXPIRED;

        case CERT_E_ROLE:
        case CERT_E_PURPOSE:
        case CERT_E_WRONG_USAGE:
            return SEC_E_CERT_WRONG_USAGE;

        case CERT_E_REVOCATION_FAILURE:
            return CERT_E_REVOCATION_FAILURE;

        default:
            return SEC_E_CERT_UNKNOWN;
    }
}


/**
 * @brief Checks the server certificate and takes its public key.
 *
 * The chain must hold up apart from an unknown root and a name mismatch.
 * A second check with those included decides whether the server counts
 * as authenticated by its certificate.
 */
static
NTSTATUS
TspGetServerKey(
    _In_ PTSP_CONTEXT Context,
    _In_ PSecBuffer Chain,
    _In_opt_ PSecBuffer Ocsp,
    _In_opt_ PCWSTR Target)
{
    static LPSTR Usages[] = {szOID_PKIX_KP_SERVER_AUTH, szOID_TS_KP_TS_SERVER_AUTH};
    PCCERT_CONTEXT Certificate = NULL;
    PCCERT_CHAIN_CONTEXT ChainContext = NULL;
    CERT_CHAIN_PARA ChainPara;
    CERT_CHAIN_POLICY_PARA PolicyPara;
    CERT_CHAIN_POLICY_STATUS PolicyStatus;
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA SslPara;
    CRYPT_DATA_BLOB OcspBlob;
    PCRYPT_BIT_BLOB Bits;
    PCWSTR Slash;
    NTSTATUS Status;

    Context->CertVerified = FALSE;

    if (Chain->pvBuffer == NULL || Chain->cbBuffer <= sizeof(ULONG))
        return SEC_E_INVALID_TOKEN;

    Status = TspCertificateFromChain(Chain->pvBuffer, Chain->cbBuffer, &Certificate);
    if (!NT_SUCCESS(Status))
        return Status;

    Bits = &Certificate->pCertInfo->SubjectPublicKeyInfo.PublicKey;
    Context->PublicKey = TspAlloc(max(Bits->cbData, 1));
    if (Context->PublicKey == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }
    RtlCopyMemory(Context->PublicKey, Bits->pbData, Bits->cbData);
    Context->PublicKeyLength = Bits->cbData;

    if (Ocsp != NULL && Ocsp->cbBuffer != 0)
    {
        OcspBlob.cbData = Ocsp->cbBuffer;
        OcspBlob.pbData = Ocsp->pvBuffer;
        if (!CertSetCertificateContextProperty(Certificate, CERT_OCSP_RESPONSE_PROP_ID, 0, &OcspBlob))
            WARN("Stapled OCSP response not taken (%lu)\n", GetLastError());
    }

    RtlZeroMemory(&ChainPara, sizeof(ChainPara));
    ChainPara.cbSize = sizeof(ChainPara);
    ChainPara.RequestedUsage.dwType = TspIgnoreServerAuthEku ? USAGE_MATCH_TYPE_AND : USAGE_MATCH_TYPE_OR;
    ChainPara.RequestedUsage.Usage.cUsageIdentifier = TspIgnoreServerAuthEku ? 1 : 2;
    ChainPara.RequestedUsage.Usage.rgpszUsageIdentifier = Usages;

    if (!CertGetCertificateChain(HCCE_LOCAL_MACHINE,
                                 Certificate,
                                 NULL,
                                 Certificate->hCertStore,
                                 &ChainPara,
                                 CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT |
                                 (TspCacheCrlIgnoreUnknown ? CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY : 0),
                                 NULL,
                                 &ChainContext))
    {
        Status = SEC_E_CERT_UNKNOWN;
        goto Quit;
    }

    Context->Trust = ChainContext->TrustStatus;

    RtlZeroMemory(&SslPara, sizeof(SslPara));
    SslPara.cbSize = sizeof(SslPara);
    SslPara.dwAuthType = AUTHTYPE_SERVER;
    SslPara.fdwChecks = TSP_SSL_IGNORE_UNKNOWN_CA | TSP_SSL_IGNORE_CN_INVALID;
    if (Target != NULL)
    {
        /* Only the host part of a service principal name is checked */
        Slash = wcschr(Target, L'/');
        SslPara.pwszServerName = (PWSTR)(Slash ? Slash + 1 : Target);
    }

    RtlZeroMemory(&PolicyPara, sizeof(PolicyPara));
    PolicyPara.cbSize = sizeof(PolicyPara);
    PolicyPara.dwFlags = TSP_IGNORE_REV_UNKNOWN |
                         CERT_CHAIN_POLICY_IGNORE_NOT_TIME_VALID_FLAG;
    PolicyPara.pvExtraPolicyPara = &SslPara;

    RtlZeroMemory(&PolicyStatus, sizeof(PolicyStatus));
    PolicyStatus.cbSize = sizeof(PolicyStatus);

    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, ChainContext, &PolicyPara, &PolicyStatus))
    {
        Status = SEC_E_CERT_UNKNOWN;
        goto Quit;
    }

    if (PolicyStatus.dwError != 0)
    {
        Status = TspMapPolicyError(PolicyStatus.dwError);
        goto Quit;
    }

    if (Target != NULL)
    {
        SslPara.fdwChecks = 0;
        PolicyPara.dwFlags = TspCacheCrlIgnoreUnknown ? TSP_IGNORE_REV_UNKNOWN : 0;
        RtlZeroMemory(&PolicyStatus, sizeof(PolicyStatus));
        PolicyStatus.cbSize = sizeof(PolicyStatus);

        if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, ChainContext, &PolicyPara, &PolicyStatus))
        {
            Status = SEC_E_CERT_UNKNOWN;
            goto Quit;
        }

        Context->CertVerified = (PolicyStatus.dwError == 0);
    }

Quit:
    if (!NT_SUCCESS(Status))
    {
        TspFreeSecret(Context->PublicKey, Context->PublicKeyLength);
        Context->PublicKey = NULL;
        Context->PublicKeyLength = 0;
    }

    if (ChainContext != NULL)
        CertFreeCertificateChain(ChainContext);
    CertFreeCertificateContext(Certificate);
    return Status;
}


/* CLIENT EXCHANGE *********************************************************/

static
BOOLEAN
TspIsLoopback(
    _In_opt_ PCWSTR Target)
{
    if (TspDisableLoopback || Target == NULL)
        return FALSE;

    return _wcsicmp(Target, TSP_LOOPBACK_TARGET) == 0;
}


/* Credential manager entries for the target; LSA has no credential manager yet */
static
NTSTATUS
TspLookForSavedCreds(
    _In_ PUNICODE_STRING Target,
    _In_ PLUID LogonId,
    _Out_ PTSP_PRIMARY_CREDS *Creds)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(LogonId);

    *Creds = NULL;
    return STATUS_NOT_FOUND;
}


static
NTSTATUS
TspCreateClientContext(
    _In_ PTSP_CREDENTIAL Credential,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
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
    Context->ContextRequirements = ContextRequirements;

    if (TargetName != NULL && TargetName->Length != 0)
    {
        Status = TspCopyString(&Context->Target, TargetName->Buffer, TargetName->Length, 1);
        if (!NT_SUCCESS(Status))
        {
            TspFree(Context);
            return Status;
        }
    }

    InterlockedIncrement(&Credential->References);
    Context->Credential = Credential;
    *NewContext = Context;
    return STATUS_SUCCESS;
}


/* Checks the server's pubKeyAuth answer against what the client sent */
static
NTSTATUS
TspCheckServerAnswer(
    _In_ PTSP_CONTEXT Context,
    _In_ PTSP_REQUEST Request)
{
    PUCHAR Plain = NULL;
    ULONG PlainLength = 0;
    PUCHAR Expected;
    ULONG ExpectedLength;
    NTSTATUS Status;

    Status = TspDecrypt(&Context->Inner, &Request->PubKeyAuth, &Plain, &PlainLength);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Context->Version < 5)
    {
        /* The server returns the key with its first unit incremented */
        if (Plain == NULL || PlainLength != Context->PublicKeyLength || PlainLength < sizeof(ULONG))
        {
            Status = SEC_E_LOGON_DENIED;
            goto Quit;
        }

        if (Context->Version <= 1)
            *(PULONG)Plain -= 1;
        else
            Plain[0] -= 1;

        Expected = Context->PublicKey;
        ExpectedLength = Context->PublicKeyLength;
    }
    else
    {
        if (Plain == NULL || PlainLength != TSP_HASH_SIZE)
        {
            Status = SEC_E_LOGON_DENIED;
            goto Quit;
        }

        Expected = Context->ServerHash;
        ExpectedLength = TSP_HASH_SIZE;
    }

    if (RtlCompareMemory(Plain, Expected, ExpectedLength) != ExpectedLength)
    {
        Status = SEC_E_LOGON_DENIED;
        goto Quit;
    }

    if (Context->Flags == 0 && (Context->ContextRequirements & ISC_REQ_MUTUAL_AUTH))
        Status = SEC_E_MUTUAL_AUTH_FAILED;

Quit:
    TspFreeSecret(Plain, PlainLength);
    return Status;
}


/**
 * @brief Builds the encrypted authInfo field with the credentials to delegate.
 *
 * Loopback connections send a marker instead of a password. Without a
 * delegation request the server gets empty password credentials.
 */
static
NTSTATUS
TspBuildAuthInfo(
    _In_ PTSP_CONTEXT Context,
    _Out_ PTSP_BLOB AuthInfo)
{
    PTSP_CREDENTIAL Credential = Context->Credential;
    PTSP_PRIMARY_CREDS Source;
    PTSP_PRIMARY_CREDS Clear = NULL;
    TSP_PASSWORD_CREDS Password;
    TSP_DER_WRITER Inner = {NULL, 0, 0, FALSE};
    TSP_DER_WRITER Outer = {NULL, 0, 0, FALSE};
    TSP_BLOB Empty = {NULL, 0};
    TSP_BLOB Encoded;
    LONG CredType;
    NTSTATUS Status;

    AuthInfo->Data = NULL;
    AuthInfo->Length = 0;

    if (Credential->SuppliedFlags & CREDSSP_FLAG_REDIRECT)
    {
        WARN("Redirected credentials are not supported\n");
        return STATUS_NOT_SUPPORTED;
    }

    RtlZeroMemory(&Password, sizeof(Password));

    if (Context->Loopback)
    {
        CredType = TSP_CRED_LOOPBACK;
        Encoded = Empty;
    }
    else
    {
        CredType = TSP_CRED_PASSWORD;

        if (Context->ContextRequirements & ISC_REQ_DELEGATE)
        {
            Source = Credential->Supplied;
            if (Source == NULL)
                Source = Context->Saved;
            if (Source == NULL)
                Source = Credential->Default;
            if (Source == NULL)
                return SEC_E_NO_CREDENTIALS;

            Status = TspDuplicatePrimaryCreds(Source, TRUE, &Clear);
            if (!NT_SUCCESS(Status))
                return Status;

            Password.DomainName.Data = (PUCHAR)Clear->DomainName.Buffer;
            Password.DomainName.Length = Clear->DomainName.Length;
            Password.UserName.Data = (PUCHAR)Clear->UserName.Buffer;
            Password.UserName.Length = Clear->UserName.Length;
            Password.Password.Data = (PUCHAR)Clear->Password.Buffer;
            Password.Password.Length = Clear->Password.Length;
        }

        if (!TspEncodePasswordCreds(&Password, &Inner))
        {
            TspFreePrimaryCreds(Clear);
            return STATUS_NO_MEMORY;
        }
        TspFreePrimaryCreds(Clear);

        Encoded.Data = Inner.Data;
        Encoded.Length = Inner.Length;
    }

    if (!TspEncodeCredentials(CredType, &Encoded, &Outer))
    {
        TspFreeWriter(&Inner);
        return STATUS_NO_MEMORY;
    }
    TspFreeWriter(&Inner);

    Status = TspEncrypt(&Context->Inner, Outer.Data, Outer.Length, AuthInfo);
    TspFreeWriter(&Outer);
    return Status;
}


/* Builds pubKeyAuth for the first protected message to the server */
static
NTSTATUS
TspBuildPubKeyAuth(
    _In_ PTSP_CONTEXT Context,
    _Out_ PTSP_BLOB PubKeyAuth)
{
    NTSTATUS Status;

    PubKeyAuth->Data = NULL;
    PubKeyAuth->Length = 0;

    if (Context->Version >= 5)
    {
        Status = BCryptGenRandom(NULL, Context->Nonce, TSP_NONCE_SIZE, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = TspSha256(TspClientToServer, Context->Nonce, Context->PublicKey,
                           Context->PublicKeyLength, Context->ClientHash);
        if (NT_SUCCESS(Status))
        {
            Status = TspSha256(TspServerToClient, Context->Nonce, Context->PublicKey,
                               Context->PublicKeyLength, Context->ServerHash);
        }
        if (!NT_SUCCESS(Status))
            return Status;

        return TspEncrypt(&Context->Inner, Context->ClientHash, TSP_HASH_SIZE, PubKeyAuth);
    }

    /* Servers before version 5 need the encryption oracle allowed */
    if (TspEncryptionOracle <= 1 || (Context->Version == 1 && TspEncryptionOracle < 3))
    {
        WARN("Server speaks CredSSP version %lu, refused by AllowEncryptionOracle %lu\n",
             Context->Version, TspEncryptionOracle);
        return STATUS_NOT_SUPPORTED;
    }

    return TspEncrypt(&Context->Inner, Context->PublicKey, Context->PublicKeyLength, PubKeyAuth);
}


/* Queries the package the inner context ended up with and records how the server proved itself */
static
NTSTATUS
TspNoteServerAuth(
    _In_ PTSP_CONTEXT Context,
    _In_ ULONG InnerAttributes)
{
    PSecPkgInfoW Info = NULL;
    NTSTATUS Status;

    Status = QueryContextAttributesW(&Context->Inner, SECPKG_ATTR_PACKAGE_INFO, &Info);
    if (Status != SEC_E_OK)
        return Status;

    if (Info != NULL && Info->Name != NULL && _wcsicmp(Info->Name, L"NTLM") != 0 &&
        (InnerAttributes & ISC_RET_MUTUAL_AUTH))
    {
        Context->Flags |= CREDSSP_SERVER_AUTH_NEGOTIATE;
    }

    if (Context->CertVerified)
        Context->Flags |= CREDSSP_SERVER_AUTH_CERTIFICATE;
    if (Context->Loopback)
        Context->Flags |= CREDSSP_SERVER_AUTH_LOOPBACK;

    if (Info != NULL)
        FreeContextBuffer(Info);
    return SEC_E_OK;
}


static
NTSTATUS
TspWriteToken(
    _In_ ULONG ContextRequirements,
    _In_ PTSP_DER_WRITER Encoded,
    _Inout_ PSecBuffer OutToken,
    _Inout_ PULONG ContextAttributes)
{
    PVOID Output;

    if (ContextRequirements & ISC_REQ_ALLOCATE_MEMORY)
    {
        Output = TspLsaFunctions->AllocateLsaHeap(Encoded->Length);
        if (Output == NULL)
            return STATUS_NO_MEMORY;

        RtlCopyMemory(Output, Encoded->Data, Encoded->Length);
        OutToken->pvBuffer = Output;
        OutToken->cbBuffer = Encoded->Length;
        *ContextAttributes |= ISC_RET_ALLOCATED_MEMORY;
        return STATUS_SUCCESS;
    }

    if (OutToken->pvBuffer == NULL || OutToken->cbBuffer < Encoded->Length)
    {
        OutToken->cbBuffer = Encoded->Length;
        return STATUS_BUFFER_TOO_SMALL;
    }

    RtlCopyMemory(OutToken->pvBuffer, Encoded->Data, Encoded->Length);
    OutToken->cbBuffer = Encoded->Length;
    return STATUS_SUCCESS;
}


static
VOID
TspAuditPolicyFailure(
    _In_ PTSP_CONTEXT Context,
    _In_opt_ PCWSTR Target)
{
    WARN("Delegation to %S refused by policy (source %lu)\n", Target ? Target : L"(none)", Context->Source);
}


/**
 * @brief One client step of CredSSP.
 *
 * The first call starts the inner Negotiate exchange. Later calls take the
 * decrypted TSRequest and, once TLS is up, the server certificate chain and
 * its OCSP response. After the server answers pubKeyAuth the credentials go
 * out in authInfo and the context is done.
 */
NTSTATUS
NTAPI
TspSpInitLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc InputBuffers,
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
    PSecBuffer InToken = NULL;
    PSecBuffer Chain = NULL;
    PSecBuffer Ocsp = NULL;
    PSecBuffer OutToken;
    PSecBuffer Buffer;
    TSP_REQUEST Request;
    TSP_REQUEST Reply;
    TSP_DER_WRITER Encoded = {NULL, 0, 0, FALSE};
    TSP_BLOB PubKeyAuth = {NULL, 0};
    TSP_BLOB AuthInfo = {NULL, 0};
    SecBuffer InnerIn[TSP_MAX_NEGO_TOKENS];
    SecBuffer InnerOut;
    SecBufferDesc InnerInDesc;
    SecBufferDesc InnerOutDesc;
    TimeStamp InnerExpiry;
    PWSTR Target = NULL;
    ULONG InnerAttributes = 0;
    ULONG CallFlags = 0;
    ULONG Index;
    BOOLEAN Allowed;
    NTSTATUS Result = SEC_E_OK;
    NTSTATUS Status = STATUS_SUCCESS;

    *MappedContext = FALSE;
    *ContextAttributes = 0;
    ContextData->pvBuffer = NULL;
    ContextData->cbBuffer = 0;
    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Reply, sizeof(Reply));
    RtlZeroMemory(&InnerOut, sizeof(InnerOut));
    InnerOut.BufferType = SECBUFFER_TOKEN;

    if (Credential == NULL && Context == NULL)
        return SEC_E_INVALID_HANDLE;
    if (OutputBuffers == NULL)
        return STATUS_INVALID_PARAMETER;

    /* The request, then the certificate chain, then the stapled OCSP response */
    if (InputBuffers != NULL)
    {
        for (Index = 0; Index < InputBuffers->cBuffers; Index++)
        {
            Buffer = &InputBuffers->pBuffers[Index];
            if ((Buffer->BufferType & ~SECBUFFER_ATTRMASK) != SECBUFFER_TOKEN)
                continue;

            if (InToken == NULL)
            {
                if (Buffer->cbBuffer == 0)
                    continue;
                InToken = Buffer;
            }
            else if (Chain == NULL)
            {
                Chain = Buffer;
            }
            else
            {
                Ocsp = Buffer;
            }

            Status = TspLsaFunctions->MapBuffer(Buffer, Buffer);
            if (!NT_SUCCESS(Status))
                return Status;

            if (Ocsp != NULL)
                break;
        }
    }

    OutToken = TspFindToken(OutputBuffers, 0);
    if (OutToken == NULL)
        return STATUS_INVALID_PARAMETER;
    Status = TspLsaFunctions->MapBuffer(OutToken, OutToken);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Context != NULL)
    {
        if (InToken == NULL || InToken->pvBuffer == NULL)
            return STATUS_INVALID_PARAMETER;
        if (Context->Done)
            return STATUS_INVALID_PARAMETER;

        if (Credential != NULL && Credential != Context->Credential)
        {
            Status = SEC_E_WRONG_CREDENTIAL_HANDLE;
            goto Fail;
        }
        Credential = Context->Credential;

        if (!TspDecodeRequest(InToken->pvBuffer, InToken->cbBuffer, &Request))
        {
            Status = SEC_E_INVALID_TOKEN;
            goto Fail;
        }

        if ((Request.Present & TSP_FIELD_ERROR_CODE) && Request.ErrorCode < 0)
        {
            Status = Request.ErrorCode;
            goto Fail;
        }

        /* The version of the first answer holds for the whole exchange */
        if (Context->Version == 0)
            Context->Version = Request.Version;
        if (Request.Version == 0 || Request.Version != Context->Version)
        {
            Status = SEC_E_INVALID_TOKEN;
            goto Fail;
        }
    }
    else
    {
        if (InToken != NULL)
            return STATUS_INVALID_PARAMETER;

        Status = TspCreateClientContext(Credential, TargetName, ContextRequirements, &Context);
        if (!NT_SUCCESS(Status))
            return Status;
        NewContext = TRUE;

        Status = TspLsaFunctions->GetExtendedCallFlags(&CallFlags);
        if (!NT_SUCCESS(Status))
            goto Fail;

        if (Credential->Supplied == NULL && (CallFlags & SECPKG_CALL_URGENT))
        {
            Status = SEC_E_NO_CREDENTIALS;
            goto Fail;
        }

        /* Redirected credentials cannot also be delegated */
        if (ContextRequirements & Credential->SuppliedFlags & ISC_REQ_DELEGATE)
        {
            Status = SEC_E_INVALID_PARAMETER;
            goto Fail;
        }

        if (Credential->Supplied == NULL && Context->Target.Length != 0)
        {
            Status = TspLookForSavedCreds(&Context->Target, &Credential->LogonId, &Context->Saved);
            if (Status == STATUS_NOT_FOUND)
                Status = STATUS_SUCCESS;
            if (!NT_SUCCESS(Status))
                goto Fail;
        }

        if (Credential->Supplied != NULL)
        {
            Context->Source = TSP_SOURCE_FRESH;
        }
        else if (Context->Saved != NULL)
        {
            Context->Source = TSP_SOURCE_SAVED;
        }
        else
        {
            if (Credential->Default == NULL && (ContextRequirements & ISC_REQ_DELEGATE))
            {
                Status = SEC_E_NO_CREDENTIALS;
                goto Fail;
            }
            Context->Source = TSP_SOURCE_DEFAULT;
        }
    }

    Target = Context->Target.Buffer;

    if (NewContext && (ContextRequirements & ISC_REQ_DELEGATE))
    {
        if (Context->Source != TSP_SOURCE_DEFAULT || !TspIsLoopback(Target))
        {
            Status = TspIsDelegationAllowed(Target, Context->Source, &Allowed);
            if (!NT_SUCCESS(Status) || !Allowed)
            {
                TspAuditPolicyFailure(Context, Target);
                Status = SEC_E_DELEGATION_POLICY;
                goto Fail;
            }
        }
        else
        {
            Context->Loopback = TRUE;
        }
    }

    if (Chain != NULL && Context->PublicKey == NULL)
    {
        Status = TspGetServerKey(Context, Chain, Ocsp, Target);
        if (!NT_SUCCESS(Status))
            goto Fail;

        if (Context->PublicKeyLength < sizeof(ULONG))
        {
            Status = SEC_E_UNKNOWN_CREDENTIALS;
            goto Fail;
        }
    }

    Reply.Version = TSP_PROTOCOL_VERSION;

    if (Request.Present & TSP_FIELD_PUB_KEY_AUTH)
    {
        /* The server proved it holds the TLS key; hand over the credentials */
        Status = TspCheckServerAnswer(Context, &Request);
        if (NT_SUCCESS(Status))
            Status = TspBuildAuthInfo(Context, &AuthInfo);
        if (!NT_SUCCESS(Status))
            goto Fail;

        Reply.Present |= TSP_FIELD_AUTH_INFO;
        Reply.AuthInfo = AuthInfo;

        Status = TspMapClientContext(Context, ContextData);
        if (!NT_SUCCESS(Status))
            goto Fail;
        *MappedContext = TRUE;

        Context->Done = TRUE;
        Result = SEC_E_OK;
        goto Output;
    }

    for (Index = 0; Index < Request.TokenCount; Index++)
    {
        InnerIn[Index].BufferType = SECBUFFER_TOKEN;
        InnerIn[Index].cbBuffer = Request.Tokens[Index].Length;
        InnerIn[Index].pvBuffer = Request.Tokens[Index].Data;
    }
    InnerInDesc.ulVersion = SECBUFFER_VERSION;
    InnerInDesc.cBuffers = Request.TokenCount;
    InnerInDesc.pBuffers = InnerIn;

    InnerOutDesc.ulVersion = SECBUFFER_VERSION;
    InnerOutDesc.cBuffers = 1;
    InnerOutDesc.pBuffers = &InnerOut;

    Result = InitializeSecurityContextW(&Credential->Inner,
                                        Context->HasInner ? &Context->Inner : NULL,
                                        Target,
                                        TSP_INNER_REQUIREMENTS,
                                        0,
                                        TargetDataRep,
                                        Request.TokenCount ? &InnerInDesc : NULL,
                                        0,
                                        &Context->Inner,
                                        &InnerOutDesc,
                                        &InnerAttributes,
                                        &InnerExpiry);
    if (Result < 0)
    {
        Status = RtlGetLastNtStatus();
        if (NT_SUCCESS(Status))
            Status = Result;
        goto Fail;
    }
    Context->HasInner = TRUE;

    if (Result == SEC_I_COMPLETE_NEEDED || Result == SEC_I_COMPLETE_AND_CONTINUE)
    {
        Status = CompleteAuthToken(&Context->Inner, &InnerOutDesc);
        if (!NT_SUCCESS(Status))
            goto Fail;
        Result = (Result == SEC_I_COMPLETE_AND_CONTINUE) ? SEC_I_CONTINUE_NEEDED : SEC_E_OK;
    }

    if (InnerOut.pvBuffer != NULL && InnerOut.cbBuffer != 0)
    {
        Reply.Present |= TSP_FIELD_NEGO_TOKENS;
        Reply.Tokens[0].Data = InnerOut.pvBuffer;
        Reply.Tokens[0].Length = InnerOut.cbBuffer;
        Reply.TokenCount = 1;
    }

    if (Result == SEC_I_CONTINUE_NEEDED)
        goto Output;

    /* Authenticated; bind the TLS key into the exchange */
    if (!(InnerAttributes & ISC_RET_CONFIDENTIALITY) || Context->PublicKey == NULL)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Fail;
    }

    Status = TspNoteServerAuth(Context, InnerAttributes);
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (Context->Flags == 0)
    {
        if ((ContextRequirements & ISC_REQ_DELEGATE) && !Context->Loopback)
        {
            Status = TspIsNtlmServerAuthAllowed(Target, Context->Source, &Allowed);
            if (!NT_SUCCESS(Status) || !Allowed)
            {
                TspAuditPolicyFailure(Context, Target);
                Status = SEC_E_POLICY_NLTM_ONLY;
                goto Fail;
            }
        }

        if (ContextRequirements & ISC_REQ_MUTUAL_AUTH)
        {
            Status = TspMapClientContext(Context, ContextData);
            if (!NT_SUCCESS(Status))
                goto Fail;
            *MappedContext = TRUE;
        }
    }

    Status = TspBuildPubKeyAuth(Context, &PubKeyAuth);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Reply.Present |= TSP_FIELD_PUB_KEY_AUTH;
    Reply.PubKeyAuth = PubKeyAuth;
    if (Context->Version >= 5)
    {
        Reply.Present |= TSP_FIELD_CLIENT_NONCE;
        Reply.ClientNonce.Data = Context->Nonce;
        Reply.ClientNonce.Length = TSP_NONCE_SIZE;
    }
    Result = SEC_I_CONTINUE_NEEDED;

Output:
    if (!TspEncodeRequest(&Reply, &Encoded))
    {
        Status = STATUS_NO_MEMORY;
        goto Fail;
    }

    Status = TspWriteToken(ContextRequirements, &Encoded, OutToken, ContextAttributes);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* Mutual authentication is only claimed when the server really proved itself */
    if (ContextRequirements & ISC_REQ_DELEGATE)
    {
        if (InnerAttributes & ISC_RET_MUTUAL_AUTH)
            *ContextAttributes |= ISC_RET_MUTUAL_AUTH;
    }
    else if (Context->Flags != 0)
    {
        *ContextAttributes |= ISC_RET_MUTUAL_AUTH;
    }

    *NewContextHandle = (LSA_SEC_HANDLE)Context;
    ((PLARGE_INTEGER)ExpirationTime)->QuadPart = TSP_NEVER_EXPIRES;
    Status = Result;
    goto Quit;

Fail:
    if (*MappedContext && ContextData->pvBuffer != NULL)
    {
        RtlSecureZeroMemory(ContextData->pvBuffer, ContextData->cbBuffer);
        TspLsaFunctions->FreeLsaHeap(ContextData->pvBuffer);
        ContextData->pvBuffer = NULL;
        ContextData->cbBuffer = 0;
        *MappedContext = FALSE;
    }

    if (NewContext)
        TspFreeContext(Context);
    else if (Context != NULL)
        Context->Done = TRUE;

Quit:
    if (InnerOut.pvBuffer != NULL)
        FreeContextBuffer(InnerOut.pvBuffer);
    TspFreeSecret(PubKeyAuth.Data, PubKeyAuth.Length);
    TspFreeSecret(AuthInfo.Data, AuthInfo.Length);
    TspFreeWriter(&Encoded);
    return Status;
}
