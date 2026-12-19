/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Package entry points, parameters and shared helpers
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

#define KRB_PARAMETERS_KEY  L"SYSTEM\\CurrentControlSet\\Control\\Lsa\\Kerberos\\Parameters"
#define KRB_POLICY_KEY      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System\\Kerberos\\Parameters"

/* lsasrv internals used for the machine account, see lsarpc.c */
typedef PVOID KRB_LSAPR_HANDLE;

typedef struct _KRB_LSAPR_CIPHER
{
    ULONG Length;
    ULONG MaximumLength;
    PUCHAR Buffer;
} KRB_LSAPR_CIPHER, *PKRB_LSAPR_CIPHER;

typedef struct _KRB_LSAPR_DNS_DOMAIN
{
    UNICODE_STRING Name;
    UNICODE_STRING DnsDomainName;
    UNICODE_STRING DnsForestName;
    GUID DomainGuid;
    PSID Sid;
} KRB_LSAPR_DNS_DOMAIN, *PKRB_LSAPR_DNS_DOMAIN;

#ifndef SECRET_QUERY_VALUE
#define SECRET_QUERY_VALUE 0x00000002
#endif

NTSYSAPI
NTSTATUS
NTAPI
RtlUnicodeToUTF8N(
    _Out_writes_bytes_to_(MaxBytes, *ActualBytes) PCHAR Destination,
    _In_ ULONG MaxBytes,
    _Out_ PULONG ActualBytes,
    _In_reads_bytes_(SourceBytes) PCWCH Source,
    _In_ ULONG SourceBytes);

NTSTATUS WINAPI LsaIOpenPolicyTrusted(KRB_LSAPR_HANDLE *PolicyHandle);
NTSTATUS WINAPI LsarClose(KRB_LSAPR_HANDLE *ObjectHandle);
NTSTATUS WINAPI LsarOpenSecret(KRB_LSAPR_HANDLE PolicyHandle, PUNICODE_STRING SecretName,
                               ACCESS_MASK DesiredAccess, KRB_LSAPR_HANDLE *SecretHandle);
NTSTATUS WINAPI LsarQuerySecret(KRB_LSAPR_HANDLE SecretHandle, PKRB_LSAPR_CIPHER *CurrentValue,
                                PLARGE_INTEGER CurrentValueSetTime, PKRB_LSAPR_CIPHER *OldValue,
                                PLARGE_INTEGER OldValueSetTime);
NTSTATUS WINAPI LsarQueryInformationPolicy(KRB_LSAPR_HANDLE PolicyHandle,
                                           POLICY_INFORMATION_CLASS InformationClass,
                                           PVOID *PolicyInformation);
VOID NTAPI LsaIFree_LSAPR_CR_CIPHER_VALUE(PKRB_LSAPR_CIPHER CipherValue);
VOID NTAPI LsaIFree_LSAPR_POLICY_INFORMATION(POLICY_INFORMATION_CLASS InformationClass,
                                             PVOID PolicyInformation);

PLSA_SECPKG_FUNCTION_TABLE KrbLsa;
PSECPKG_DLL_FUNCTIONS KrbUser;
ULONG_PTR KrbPackageId;
KRB_PARAMETERS KrbParams;
RTL_CRITICAL_SECTION KrbLock;
BOOLEAN KrbInLsa;
UNICODE_STRING KrbMachineName;
UNICODE_STRING KrbDnsDomain;
UNICODE_STRING KrbNetbiosDomain;
UNICODE_STRING KrbMachineRealm;
PSID KrbDomainSid;
LARGE_INTEGER KrbSkew;

static BOOLEAN KrbLockReady;

/* Current and previous machine password */
static UNICODE_STRING KrbMachinePassword[2];

/* HELPERS ******************************************************************/

PVOID
KrbAlloc(
    _In_ SIZE_T Size)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size ? Size : 1);
}


VOID
KrbFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}


NTSTATUS
KrbDupWide(
    _Out_ PUNICODE_STRING Target,
    _In_reads_(Chars) PCWSTR Source,
    _In_ ULONG Chars)
{
    RtlZeroMemory(Target, sizeof(*Target));

    if (Chars > (MAXUSHORT / sizeof(WCHAR)) - 1)
        return STATUS_NAME_TOO_LONG;

    Target->Buffer = KrbAlloc((Chars + 1) * sizeof(WCHAR));
    if (Target->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Chars != 0)
        RtlCopyMemory(Target->Buffer, Source, Chars * sizeof(WCHAR));
    Target->Length = (USHORT)(Chars * sizeof(WCHAR));
    Target->MaximumLength = Target->Length + sizeof(WCHAR);
    return STATUS_SUCCESS;
}


NTSTATUS
KrbDupString(
    _Out_ PUNICODE_STRING Target,
    _In_opt_ PCUNICODE_STRING Source)
{
    if (Source == NULL || Source->Buffer == NULL)
        return KrbDupWide(Target, L"", 0);

    return KrbDupWide(Target, Source->Buffer, Source->Length / sizeof(WCHAR));
}


VOID
KrbFreeString(
    _Inout_ PUNICODE_STRING String)
{
    if (String->Buffer != NULL)
    {
        RtlSecureZeroMemory(String->Buffer, String->MaximumLength);
        KrbFree(String->Buffer);
    }

    RtlZeroMemory(String, sizeof(*String));
}


VOID
KrbUpcaseString(
    _Inout_ PUNICODE_STRING String)
{
    ULONG Index;

    for (Index = 0; Index < String->Length / sizeof(WCHAR); Index++)
        String->Buffer[Index] = RtlUpcaseUnicodeChar(String->Buffer[Index]);
}


NTSTATUS
KrbUtf8ToUnicode(
    _In_ const KRB_DATA *Utf8,
    _Out_ PUNICODE_STRING String)
{
    ULONG Bytes = 0;
    NTSTATUS Status;

    RtlZeroMemory(String, sizeof(*String));

    if (Utf8->Length == 0)
        return KrbDupWide(String, L"", 0);

    Status = RtlUTF8ToUnicodeN(NULL, 0, &Bytes, (PCCH)Utf8->Data, Utf8->Length);
    if (!NT_SUCCESS(Status) && Status != STATUS_SOME_NOT_MAPPED)
        return Status;
    if (Bytes > MAXUSHORT - sizeof(WCHAR))
        return STATUS_NAME_TOO_LONG;

    String->Buffer = KrbAlloc(Bytes + sizeof(WCHAR));
    if (String->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlUTF8ToUnicodeN(String->Buffer, Bytes, &Bytes, (PCCH)Utf8->Data, Utf8->Length);
    String->Length = (USHORT)Bytes;
    String->MaximumLength = (USHORT)(Bytes + sizeof(WCHAR));
    return STATUS_SUCCESS;
}


NTSTATUS
KrbUnicodeToUtf8(
    _In_ PCUNICODE_STRING String,
    _Out_ PKRB_DATA Utf8)
{
    ULONG Bytes = 0;
    NTSTATUS Status;

    Utf8->Data = NULL;
    Utf8->Length = 0;

    if (String->Length != 0)
    {
        Status = RtlUnicodeToUTF8N(NULL, 0, &Bytes, String->Buffer, String->Length);
        if (!NT_SUCCESS(Status) && Status != STATUS_SOME_NOT_MAPPED)
            return Status;
    }

    Utf8->Data = KrbAlloc(Bytes + 1);
    if (Utf8->Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Bytes != 0)
        RtlUnicodeToUTF8N((PCHAR)Utf8->Data, Bytes, &Bytes, String->Buffer, String->Length);
    Utf8->Length = Bytes;
    return STATUS_SUCCESS;
}


VOID
KrbGetTime(
    _Out_ PLARGE_INTEGER Now,
    _Out_opt_ PULONG Usec)
{
    LARGE_INTEGER System;

    NtQuerySystemTime(&System);

    /* Kerberos times carry whole seconds plus a microsecond field */
    if (Usec != NULL)
        *Usec = (ULONG)((System.QuadPart % 10000000) / 10);
    Now->QuadPart = System.QuadPart - (System.QuadPart % 10000000);
}


static
ULONG
KrbReadDword(
    _In_ HKEY Key,
    _In_ HKEY Policy,
    _In_ PCWSTR Name,
    _In_ ULONG Default)
{
    ULONG Value;
    ULONG Type;
    ULONG Size = sizeof(Value);

    /* Policy settings win over the local ones */
    if (Policy != NULL &&
        RegQueryValueExW(Policy, Name, NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD)
    {
        return Value;
    }

    Size = sizeof(Value);
    if (Key != NULL &&
        RegQueryValueExW(Key, Name, NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD)
    {
        return Value;
    }

    return Default;
}


VOID
KrbReadParameters(VOID)
{
    HKEY Key = NULL;
    HKEY Policy = NULL;
    PKRB_PARAMETERS P = &KrbParams;

    RegOpenKeyExW(HKEY_LOCAL_MACHINE, KRB_PARAMETERS_KEY, 0, KEY_READ, &Key);
    RegOpenKeyExW(HKEY_LOCAL_MACHINE, KRB_POLICY_KEY, 0, KEY_READ, &Policy);

    P->SkewTime = KrbReadDword(Key, Policy, L"SkewTime", 5);
    P->MaxPacketSize = min(KrbReadDword(Key, Policy, L"MaxPacketSize", 0), 0x10000);
    P->MaxTcpPacketSize = KrbReadDword(Key, Policy, L"MaxTcpPacketSize", 96000);
    P->StartupTime = KrbReadDword(Key, Policy, L"StartupTime", 120);
    P->KdcWaitTime = KrbReadDword(Key, Policy, L"KdcWaitTime", 5);
    P->KdcBackoffTime = KrbReadDword(Key, Policy, L"KdcBackoffTime", 5);
    P->KdcSendRetries = KrbReadDword(Key, Policy, L"KdcSendRetries", 3);
    P->DefaultEncryptionType = KrbReadDword(Key, Policy, L"DefaultEncryptionType", KRB_ETYPE_AES256_SHA1);
    P->MaxReferralCount = KrbReadDword(Key, Policy, L"MaxReferralCount", 3);
    P->MaximumTickets = KrbReadDword(Key, Policy, L"MaximumTickets", 2000);
    P->TgtRenewalTime = KrbReadDword(Key, Policy, L"TgtRenewalTime", 900);
    P->RequestOptions = KrbReadDword(Key, Policy, L"RequestOptions", KRB_KDC_CANONICALIZE);
    P->FarKdcTimeout = KrbReadDword(Key, Policy, L"FarKdcTimeout", 10);
    P->NearKdcTimeout = KrbReadDword(Key, Policy, L"NearKdcTimeout", 30);
    P->RetryPdc = KrbReadDword(Key, Policy, L"RetryPDC", 0);
    P->CacheS4UTickets = KrbReadDword(Key, Policy, L"CacheS4UTickets", 1);
    P->KdcValidation = KrbReadDword(Key, Policy, L"KdcValidation", 1);
    P->MaxTokenSize = KrbReadDword(Key, Policy, L"MaxTokenSize", KRB_MAX_TOKEN);
    P->AllowTgtSessionKey = KrbReadDword(Key, Policy, L"AllowTgtSessionKey", 0);

    /* Unset policy allows RC4 and both AES types, never DES */
    P->SupportedEncryptionTypes = KrbReadDword(Key, Policy, L"SupportedEncryptionTypes", 0x1C);

    if (P->KdcSendRetries == 0)
        P->KdcSendRetries = 1;
    if (P->MaxReferralCount == 0)
        P->MaxReferralCount = 3;

    KrbSkew.QuadPart = (LONGLONG)P->SkewTime * 60 * 10000000;

    if (Key != NULL)
        RegCloseKey(Key);
    if (Policy != NULL)
        RegCloseKey(Policy);
}


/* Matches the KDC error mapping of the Windows client */
NTSTATUS
KrbMapKdcError(
    _In_ LONG ErrorCode)
{
    switch (ErrorCode)
    {
        case 0:
            return STATUS_SUCCESS;
        case 5:
        case 75:
        case 76:
            return STATUS_PKINIT_NAME_MISMATCH;
        case KRB_ERR_C_PRINCIPAL_UNKNOWN:
            return STATUS_NO_SUCH_USER;
        case KRB_ERR_S_PRINCIPAL_UNKNOWN:
            return STATUS_NO_TRUST_SAM_ACCOUNT;
        case 12:
            return STATUS_ACCOUNT_RESTRICTION;
        case KRB_ERR_ETYPE_NOSUPP:
        case 80:
            return STATUS_KDC_UNKNOWN_ETYPE;
        case 16:
            return STATUS_NOT_SUPPORTED;
        case 18:
            return STATUS_ACCOUNT_DISABLED;
        case 23:
            return STATUS_PASSWORD_EXPIRED;
        case KRB_ERR_PREAUTH_FAILED:
        case KRB_ERR_PREAUTH_REQUIRED:
        case 41:
            return STATUS_WRONG_PASSWORD;
        case 27:
        case 69:
            return STATUS_USER2USER_REQUIRED;
        case 28:
            return STATUS_TRUST_FAILURE;
        case 29:
        case KRB_ERR_WRONG_REALM:
            return STATUS_NO_LOGON_SERVERS;
        case 32:
        case 33:
        case KRB_AP_ERR_SKEW:
        case 90:
            return STATUS_TIME_DIFFERENCE_AT_DC;
        case 35:
            return SEC_E_WRONG_PRINCIPAL;
        case 39:
        case 40:
        case 71:
            return STATUS_INVALID_PARAMETER;
        case 45:
            return STATUS_KDC_INVALID_REQUEST;
        case KRB_ERR_RESPONSE_TOO_BIG:
            return STATUS_INVALID_BUFFER_SIZE;
        case 60:
            return STATUS_INSUFFICIENT_RESOURCES;
        case 70:
            return TRUST_E_SYSTEM_ERROR;
        case 72:
            return CRYPT_E_REVOKED;
        case 73:
            return CRYPT_E_NO_REVOCATION_CHECK;
        case 74:
            return CRYPT_E_REVOCATION_OFFLINE;
        case 77:
            return CERT_E_WRONG_USAGE;
        default:
            break;
    }

    if ((ULONG)ErrorCode == 0x80000004)
        return STATUS_NAME_TOO_LONG;

    return STATUS_LOGON_FAILURE;
}


/* MACHINE ACCOUNT **********************************************************/

static
NTSTATUS
KrbCopyMachineSecret(
    _In_opt_ PKRB_LSAPR_CIPHER Cipher,
    _Out_ PUNICODE_STRING Password)
{
    ULONG Chars;

    RtlZeroMemory(Password, sizeof(*Password));
    if (Cipher == NULL || Cipher->Buffer == NULL)
        return STATUS_SUCCESS;

    /* Trailing NULs depend on how the joiner stored the secret */
    Chars = max(Cipher->Length, Cipher->MaximumLength) / sizeof(WCHAR);
    while (Chars != 0 && ((PWCHAR)Cipher->Buffer)[Chars - 1] == UNICODE_NULL)
        Chars--;

    return KrbDupWide(Password, (PCWSTR)Cipher->Buffer, Chars);
}


NTSTATUS
KrbLoadMachineIdentity(VOID)
{
    KRB_LSAPR_HANDLE Policy = NULL;
    KRB_LSAPR_HANDLE Secret = NULL;
    PKRB_LSAPR_DNS_DOMAIN DnsInfo = NULL;
    PKRB_LSAPR_CIPHER Current = NULL;
    PKRB_LSAPR_CIPHER Old = NULL;
    UNICODE_STRING SecretName = RTL_CONSTANT_STRING(L"$MACHINE.ACC");
    WCHAR Buffer[256];
    ULONG Size;
    NTSTATUS Status;

    KrbFreeString(&KrbMachineName);
    KrbFreeString(&KrbDnsDomain);
    KrbFreeString(&KrbNetbiosDomain);
    KrbFreeString(&KrbMachineRealm);
    KrbFreeString(&KrbMachinePassword[0]);
    KrbFreeString(&KrbMachinePassword[1]);
    KrbFree(KrbDomainSid);
    KrbDomainSid = NULL;

    Size = ARRAYSIZE(Buffer);
    if (!GetComputerNameExW(ComputerNameNetBIOS, Buffer, &Size))
        return STATUS_INTERNAL_ERROR;

    Status = KrbDupWide(&KrbMachineName, Buffer, Size);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LsaIOpenPolicyTrusted(&Policy);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LsarQueryInformationPolicy(Policy, PolicyDnsDomainInformation, (PVOID *)&DnsInfo);
    if (NT_SUCCESS(Status) && DnsInfo != NULL)
    {
        if (DnsInfo->Sid != NULL && RtlValidSid(DnsInfo->Sid))
        {
            Size = RtlLengthSid(DnsInfo->Sid);
            KrbDomainSid = KrbAlloc(Size);
            if (KrbDomainSid != NULL)
                RtlCopySid(Size, KrbDomainSid, DnsInfo->Sid);
        }

        KrbDupString(&KrbNetbiosDomain, &DnsInfo->Name);
        KrbDupString(&KrbDnsDomain, &DnsInfo->DnsDomainName);
        LsaIFree_LSAPR_POLICY_INFORMATION(PolicyDnsDomainInformation, DnsInfo);
    }

    /* A joined machine without a stored DNS name falls back to TCP/IP's */
    if (KrbDomainSid != NULL && KrbDnsDomain.Length == 0)
    {
        KrbFreeString(&KrbDnsDomain);
        Size = ARRAYSIZE(Buffer);
        if (GetComputerNameExW(ComputerNameDnsDomain, Buffer, &Size) && Size != 0)
            KrbDupWide(&KrbDnsDomain, Buffer, Size);
    }

    if (KrbDomainSid == NULL || KrbDnsDomain.Length == 0)
    {
        LsarClose(&Policy);
        TRACE("Machine is not joined to a domain\n");
        return STATUS_NO_TRUST_LSA_SECRET;
    }

    Status = KrbDupString(&KrbMachineRealm, &KrbDnsDomain);
    if (NT_SUCCESS(Status))
        KrbUpcaseString(&KrbMachineRealm);

    if (NT_SUCCESS(Status))
        Status = LsarOpenSecret(Policy, &SecretName, SECRET_QUERY_VALUE, &Secret);
    if (NT_SUCCESS(Status))
    {
        Status = LsarQuerySecret(Secret, &Current, NULL, &Old, NULL);
        if (NT_SUCCESS(Status))
        {
            KrbCopyMachineSecret(Current, &KrbMachinePassword[0]);
            KrbCopyMachineSecret(Old, &KrbMachinePassword[1]);
        }

        if (Current != NULL)
        {
            RtlSecureZeroMemory(Current->Buffer, Current->MaximumLength);
            LsaIFree_LSAPR_CR_CIPHER_VALUE(Current);
        }
        if (Old != NULL)
        {
            RtlSecureZeroMemory(Old->Buffer, Old->MaximumLength);
            LsaIFree_LSAPR_CR_CIPHER_VALUE(Old);
        }
        LsarClose(&Secret);
    }

    LsarClose(&Policy);

    if (NT_SUCCESS(Status) && KrbMachinePassword[0].Length == 0)
        Status = STATUS_NO_TRUST_LSA_SECRET;

    TRACE("Machine %wZ in realm %wZ (0x%08lx)\n", &KrbMachineName, &KrbMachineRealm, Status);
    return Status;
}


/* Hands out the current (0) or previous (1) machine password */
PCUNICODE_STRING
KrbGetMachinePassword(
    _In_ ULONG Which)
{
    if (Which >= ARRAYSIZE(KrbMachinePassword) || KrbMachinePassword[Which].Length == 0)
        return NULL;

    return &KrbMachinePassword[Which];
}


/* LSA MODE ENTRY POINTS ****************************************************/

static
NTSTATUS
KrbCommonInit(VOID)
{
    NTSTATUS Status;

    if (!KrbLockReady)
    {
        Status = RtlInitializeCriticalSection(&KrbLock);
        if (!NT_SUCCESS(Status))
            return Status;
        KrbLockReady = TRUE;
    }

    return KrbCryptoInitialize();
}


NTSTATUS
NTAPI
SpInitialize(
    _In_ ULONG_PTR PackageId,
    _In_ PSECPKG_PARAMETERS Parameters,
    _In_ PLSA_SECPKG_FUNCTION_TABLE FunctionTable)
{
    NTSTATUS Status;

    TRACE("SpInitialize(0x%Ix %p %p)\n", PackageId, Parameters, FunctionTable);

    UNREFERENCED_PARAMETER(Parameters);

    Status = KrbCommonInit();
    if (!NT_SUCCESS(Status))
        return Status;

    KrbPackageId = PackageId;
    KrbLsa = FunctionTable;
    KrbInLsa = TRUE;

    KrbReadParameters();
    KrbKdcInitialize();

    /* A workgroup machine still serves explicit credentials */
    KrbLoadMachineIdentity();
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
SpShutdown(VOID)
{
    TRACE("SpShutdown\n");
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
SpGetInfo(
    _Out_ PSecPkgInfoW PackageInfo)
{
    PackageInfo->fCapabilities = KRB_CAPABILITIES;
    PackageInfo->wVersion = KRB_PACKAGE_VERSION;
    PackageInfo->wRPCID = KRB_RPC_ID;
    PackageInfo->cbMaxToken = KrbParams.MaxTokenSize ? KrbParams.MaxTokenSize : KRB_MAX_TOKEN;
    PackageInfo->Name = (SEC_WCHAR *)KRB_PACKAGE_NAME;
    PackageInfo->Comment = (SEC_WCHAR *)KRB_PACKAGE_COMMENT;
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
SpLsaModeInitialize(
    _In_ ULONG LsaVersion,
    _Out_ PULONG PackageVersion,
    _Out_ PSECPKG_FUNCTION_TABLE *ppTables,
    _Out_ PULONG pcTables)
{
    TRACE("SpLsaModeInitialize(0x%lx)\n", LsaVersion);

    if (LsaVersion != SECPKG_INTERFACE_VERSION)
        return STATUS_INVALID_PARAMETER;

    *PackageVersion = SECPKG_INTERFACE_VERSION_7;
    *ppTables = &KrbLsaTable;
    *pcTables = 1;
    return STATUS_SUCCESS;
}


/* Authentication package view, so LsaLookupAuthenticationPackage finds us */
NTSTATUS
NTAPI
LsaApInitializePackage(
    _In_ ULONG AuthenticationPackageId,
    _In_ PLSA_DISPATCH_TABLE LsaDispatchTable,
    _In_opt_ PLSA_STRING Database,
    _In_opt_ PLSA_STRING Confidentiality,
    _Out_ PLSA_STRING *AuthenticationPackageName)
{
    PLSA_STRING Name;
    NTSTATUS Status;

    TRACE("LsaApInitializePackage(%lu)\n", AuthenticationPackageId);

    UNREFERENCED_PARAMETER(Database);
    UNREFERENCED_PARAMETER(Confidentiality);

    Status = KrbCommonInit();
    if (!NT_SUCCESS(Status))
        return Status;

    Name = LsaDispatchTable->AllocateLsaHeap(sizeof(*Name));
    if (Name == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Name->Buffer = LsaDispatchTable->AllocateLsaHeap(sizeof(KRB_PACKAGE_NAME_A));
    if (Name->Buffer == NULL)
    {
        LsaDispatchTable->FreeLsaHeap(Name);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(Name->Buffer, KRB_PACKAGE_NAME_A, sizeof(KRB_PACKAGE_NAME_A));
    Name->Length = sizeof(KRB_PACKAGE_NAME_A) - 1;
    Name->MaximumLength = sizeof(KRB_PACKAGE_NAME_A);
    *AuthenticationPackageName = Name;
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
LsaApCallPackage(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    return KrbCallPackage(ClientRequest,
                          ProtocolSubmitBuffer,
                          ClientBufferBase,
                          SubmitBufferLength,
                          ProtocolReturnBuffer,
                          ReturnBufferLength,
                          ProtocolStatus);
}


NTSTATUS
NTAPI
LsaApCallPackageUntrusted(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    return KrbCallPackageUntrusted(ClientRequest,
                                   ProtocolSubmitBuffer,
                                   ClientBufferBase,
                                   SubmitBufferLength,
                                   ProtocolReturnBuffer,
                                   ReturnBufferLength,
                                   ProtocolStatus);
}


NTSTATUS
NTAPI
LsaApCallPackagePassthrough(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    return KrbCallPackagePassthrough(ClientRequest,
                                     ProtocolSubmitBuffer,
                                     ClientBufferBase,
                                     SubmitBufferLength,
                                     ProtocolReturnBuffer,
                                     ReturnBufferLength,
                                     ProtocolStatus);
}


VOID
NTAPI
LsaApLogonTerminated(
    _In_ PLUID LogonId)
{
    KrbLogonTerminated(LogonId);
}


NTSTATUS
NTAPI
LsaApLogonUserEx2(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_reads_bytes_(SubmitBufferSize) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize,
    _Outptr_result_bytebuffer_(*ProfileBufferSize) PVOID *ProfileBuffer,
    _Out_ PULONG ProfileBufferSize,
    _Out_ PLUID LogonId,
    _Out_ PNTSTATUS SubStatus,
    _Out_ PLSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Outptr_ PVOID *TokenInformation,
    _Out_ PUNICODE_STRING *AccountName,
    _Out_ PUNICODE_STRING *AuthenticatingAuthority,
    _Out_ PUNICODE_STRING *MachineName,
    _Out_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _Outptr_ PSECPKG_SUPPLEMENTAL_CRED_ARRAY *SupplementalCredentials)
{
    return KrbLogonUserEx2(ClientRequest,
                           LogonType,
                           ProtocolSubmitBuffer,
                           ClientBufferBase,
                           SubmitBufferSize,
                           ProfileBuffer,
                           ProfileBufferSize,
                           LogonId,
                           SubStatus,
                           TokenInformationType,
                           TokenInformation,
                           AccountName,
                           AuthenticatingAuthority,
                           MachineName,
                           PrimaryCredentials,
                           SupplementalCredentials);
}


/* USER MODE ENTRY POINTS ***************************************************/

NTSTATUS
NTAPI
SpUserModeInitialize(
    _In_ ULONG LsaVersion,
    _Out_ PULONG PackageVersion,
    _Out_ PSECPKG_USER_FUNCTION_TABLE *ppTables,
    _Out_ PULONG pcTables)
{
    TRACE("SpUserModeInitialize(0x%lx)\n", LsaVersion);

    if (LsaVersion != SECPKG_INTERFACE_VERSION)
        return STATUS_INVALID_PARAMETER;

    *PackageVersion = SECPKG_INTERFACE_VERSION;
    *ppTables = &KrbUserTable;
    *pcTables = 1;
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
SpInstanceInit(
    _In_ ULONG Version,
    _In_ PSECPKG_DLL_FUNCTIONS FunctionTable,
    _Inout_ PVOID *UserFunctions)
{
    NTSTATUS Status;

    TRACE("SpInstanceInit(0x%lx %p)\n", Version, FunctionTable);

    UNREFERENCED_PARAMETER(UserFunctions);

    Status = KrbCommonInit();
    if (!NT_SUCCESS(Status))
        return Status;

    KrbUser = FunctionTable;
    return STATUS_SUCCESS;
}


BOOLEAN
NTAPI
KerbIsInitialized(VOID)
{
    return KrbInLsa;
}


BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);

    return TRUE;
}
