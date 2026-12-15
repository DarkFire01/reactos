/*
 * PROJECT:     ReactOS Security Support Provider Interface
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     LogonUserExExW on top of the LSA authentication packages
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winternl.h>

/* The Wine ntsecapi.h spells its access masks with this */
#ifndef __MSABI_LONG
#define __MSABI_LONG(x) x ## l
#endif
#include <ntsecapi.h>

#include <wine/debug.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

WINE_DEFAULT_DEBUG_CHANNEL(sspicli);

#ifndef LOGON32_PROVIDER_VIRTUAL
#define LOGON32_PROVIDER_VIRTUAL 4
#endif

#define LOGON_MSV_PACKAGE_NAME "MICROSOFT_AUTHENTICATION_PACKAGE_V1_0"

/* Submit types understood by the MSV1_0 and Negotiate packages */
#define LOGON_SUBMIT_INTERACTIVE 2
#define LOGON_SUBMIT_VIRTUAL 82

/* Same layout as MSV1_0_INTERACTIVE_LOGON, which the Wine headers lack */
typedef struct _LOGON_INTERACTIVE_SUBMIT
{
    ULONG MessageType;
    UNICODE_STRING LogonDomainName;
    UNICODE_STRING UserName;
    UNICODE_STRING Password;
} LOGON_INTERACTIVE_SUBMIT, *PLOGON_INTERACTIVE_SUBMIT;

/* LSA connection shared by every LogonUserExExW call in the process */
typedef struct _LOGON_LSA_CONNECTION
{
    HANDLE LsaHandle;
    ULONG MsvPackage;
    ULONG NegotiatePackage;
} LOGON_LSA_CONNECTION, *PLOGON_LSA_CONNECTION;

static PLOGON_LSA_CONNECTION LogonConnection;

static
NTSTATUS
LogonLookupPackage(
    _In_ HANDLE LsaHandle,
    _In_ PCSTR Name,
    _Out_ PULONG Package)
{
    LSA_STRING PackageName;

    RtlInitAnsiString((PANSI_STRING)&PackageName, Name);
    return LsaLookupAuthenticationPackage(LsaHandle, &PackageName, Package);
}

static
NTSTATUS
LogonGetConnection(
    _Out_ PLOGON_LSA_CONNECTION *Connection)
{
    PLOGON_LSA_CONNECTION NewConnection;
    PLOGON_LSA_CONNECTION Existing;
    NTSTATUS Status;

    *Connection = LogonConnection;
    if (*Connection != NULL)
        return STATUS_SUCCESS;

    NewConnection = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewConnection));
    if (NewConnection == NULL)
        return STATUS_NO_MEMORY;

    Status = LsaConnectUntrusted(&NewConnection->LsaHandle);
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, NewConnection);
        return Status;
    }

    Status = LogonLookupPackage(NewConnection->LsaHandle,
                                LOGON_MSV_PACKAGE_NAME,
                                &NewConnection->MsvPackage);
    if (NT_SUCCESS(Status))
    {
        Status = LogonLookupPackage(NewConnection->LsaHandle,
                                    "Negotiate",
                                    &NewConnection->NegotiatePackage);
    }

    if (!NT_SUCCESS(Status))
    {
        LsaDeregisterLogonProcess(NewConnection->LsaHandle);
        HeapFree(GetProcessHeap(), 0, NewConnection);
        return Status;
    }

    /* Another thread may have connected first, keep the published one */
    Existing = InterlockedCompareExchangePointer((PVOID *)&LogonConnection,
                                                 NewConnection,
                                                 NULL);
    if (Existing != NULL)
    {
        LsaDeregisterLogonProcess(NewConnection->LsaHandle);
        HeapFree(GetProcessHeap(), 0, NewConnection);
        *Connection = Existing;
    }
    else
    {
        *Connection = NewConnection;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Returns the name of the local account domain in a buffer the caller frees with LsaFreeMemory.
 */
static
NTSTATUS
LogonGetAccountDomain(
    _Out_ PUNICODE_STRING DomainName,
    _Out_ PVOID *DomainInfo)
{
    PPOLICY_ACCOUNT_DOMAIN_INFO AccountDomain;
    LSA_OBJECT_ATTRIBUTES ObjectAttributes;
    LSA_HANDLE PolicyHandle;
    NTSTATUS Status;

    *DomainInfo = NULL;
    RtlZeroMemory(&ObjectAttributes, sizeof(ObjectAttributes));

    Status = LsaOpenPolicy(NULL,
                           &ObjectAttributes,
                           POLICY_VIEW_LOCAL_INFORMATION,
                           &PolicyHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LsaQueryInformationPolicy(PolicyHandle,
                                       PolicyAccountDomainInformation,
                                       (PVOID *)&AccountDomain);
    LsaClose(PolicyHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    *DomainName = AccountDomain->DomainName;
    *DomainInfo = AccountDomain;
    return STATUS_SUCCESS;
}

static
VOID
LogonAppendString(
    _Out_ PUNICODE_STRING Target,
    _In_ PCUNICODE_STRING Source,
    _Inout_ PUCHAR *Cursor)
{
    Target->Length = Source->Length;
    Target->MaximumLength = Source->Length;
    Target->Buffer = (PWSTR)*Cursor;
    RtlCopyMemory(*Cursor, Source->Buffer, Source->Length);
    *Cursor += Source->Length;
}

/**
 * @brief Finds the logon SID of a token and returns a LocalAlloc copy of it.
 */
static
PSID
LogonCopyLogonSid(
    _In_ HANDLE Token)
{
    PTOKEN_GROUPS Groups;
    PSID LogonSid = NULL;
    DWORD Length = 0;
    DWORD SidLength;
    DWORD Index;

    if (GetTokenInformation(Token, TokenGroups, NULL, 0, &Length) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        return NULL;
    }

    Groups = LocalAlloc(LMEM_FIXED, Length);
    if (Groups == NULL)
        return NULL;

    if (GetTokenInformation(Token, TokenGroups, Groups, Length, &Length))
    {
        for (Index = 0; Index < Groups->GroupCount; Index++)
        {
            if ((Groups->Groups[Index].Attributes & SE_GROUP_LOGON_ID) == 0)
                continue;

            if (!IsValidSid(Groups->Groups[Index].Sid))
                break;

            SidLength = GetLengthSid(Groups->Groups[Index].Sid);
            LogonSid = LocalAlloc(LMEM_FIXED, SidLength);
            if (LogonSid != NULL &&
                !CopySid(SidLength, LogonSid, Groups->Groups[Index].Sid))
            {
                LocalFree(LogonSid);
                LogonSid = NULL;
            }
            break;
        }
    }

    LocalFree(Groups);
    return LogonSid;
}

static
BOOL
LogonFail(
    _In_ NTSTATUS Status)
{
    SetLastError(RtlNtStatusToDosError(Status));
    return FALSE;
}

/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _In_opt_ PTOKEN_GROUPS pTokenGroups,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    static const UNICODE_STRING EmptyString = { 0, sizeof(WCHAR), (PWSTR)L"" };
    PLOGON_LSA_CONNECTION Connection;
    PLOGON_INTERACTIVE_SUBMIT LogonInfo;
    UNICODE_STRING UserName;
    UNICODE_STRING DomainName;
    UNICODE_STRING Password;
    PVOID DomainInfo = NULL;
    LSA_STRING OriginName;
    TOKEN_SOURCE Source;
    QUOTA_LIMITS LocalQuota;
    PVOID Profile = NULL;
    ULONG ProfileLength = 0;
    LUID LogonId;
    HANDLE Token = NULL;
    NTSTATUS SubStatus = STATUS_SUCCESS;
    ULONG InfoLength;
    ULONG Package;
    PUCHAR Cursor;
    PSID LogonSid;
    NTSTATUS Status;

    /* Without a provider, Negotiate serves UPNs and domain logons */
    if (dwLogonProvider == LOGON32_PROVIDER_DEFAULT)
    {
        dwLogonProvider = LOGON32_PROVIDER_WINNT50;
        if (lpszUsername != NULL &&
            (lpszDomain == NULL || lpszDomain[0] == UNICODE_NULL) &&
            wcschr(lpszUsername, L'@') == NULL)
        {
            dwLogonProvider = LOGON32_PROVIDER_WINNT40;
        }
    }
    else if (dwLogonProvider > LOGON32_PROVIDER_VIRTUAL)
    {
        return LogonFail(STATUS_INVALID_PARAMETER);
    }

    switch (dwLogonType)
    {
        case LOGON32_LOGON_INTERACTIVE:
        case LOGON32_LOGON_NETWORK:
        case LOGON32_LOGON_BATCH:
        case LOGON32_LOGON_SERVICE:
        case LOGON32_LOGON_UNLOCK:
        case LOGON32_LOGON_NETWORK_CLEARTEXT:
        case LOGON32_LOGON_NEW_CREDENTIALS:
            break;

        default:
            return LogonFail(STATUS_INVALID_PARAMETER);
    }

    Status = LogonGetConnection(&Connection);
    if (!NT_SUCCESS(Status))
        return LogonFail(Status);

    RtlInitUnicodeString(&UserName, lpszUsername);
    if (UserName.Length == 0)
        return LogonFail(STATUS_INVALID_PARAMETER);

    if (phToken != NULL)
        *phToken = NULL;

    if (ppLogonSid != NULL)
        *ppLogonSid = NULL;

    if ((ppProfileBuffer == NULL) != (pdwProfileLength == NULL))
        return LogonFail(STATUS_INVALID_PARAMETER);

    if (ppProfileBuffer != NULL)
    {
        *ppProfileBuffer = NULL;
        *pdwProfileLength = 0;
    }

    if (pQuotaLimits != NULL)
        RtlZeroMemory(pQuotaLimits, sizeof(*pQuotaLimits));
    else
        pQuotaLimits = &LocalQuota;

    /* "." stands for the local account domain */
    if (lpszDomain != NULL && wcscmp(lpszDomain, L".") == 0)
    {
        Status = LogonGetAccountDomain(&DomainName, &DomainInfo);
        if (!NT_SUCCESS(Status))
            return LogonFail(Status);
    }
    else
    {
        RtlInitUnicodeString(&DomainName, lpszDomain);
    }

    RtlInitUnicodeString(&Password, lpszPassword);

    InfoLength = sizeof(*LogonInfo) + UserName.Length + DomainName.Length + Password.Length;
    LogonInfo = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, InfoLength);
    if (LogonInfo == NULL)
    {
        if (DomainInfo != NULL)
            LsaFreeMemory(DomainInfo);
        return LogonFail(STATUS_NO_MEMORY);
    }

    if (dwLogonProvider == LOGON32_PROVIDER_VIRTUAL)
        LogonInfo->MessageType = LOGON_SUBMIT_VIRTUAL;
    else
        LogonInfo->MessageType = LOGON_SUBMIT_INTERACTIVE;

    Cursor = (PUCHAR)(LogonInfo + 1);
    LogonAppendString(&LogonInfo->UserName, &UserName, &Cursor);
    LogonAppendString(&LogonInfo->LogonDomainName,
                      (DomainName.Buffer != NULL) ? &DomainName : &EmptyString,
                      &Cursor);
    LogonAppendString(&LogonInfo->Password,
                      (Password.Buffer != NULL) ? &Password : &EmptyString,
                      &Cursor);

    if (DomainInfo != NULL)
        LsaFreeMemory(DomainInfo);

    if (dwLogonProvider == LOGON32_PROVIDER_WINNT50 ||
        dwLogonProvider == LOGON32_PROVIDER_VIRTUAL)
    {
        Package = Connection->NegotiatePackage;
    }
    else
    {
        Package = Connection->MsvPackage;
    }

    RtlInitAnsiString((PANSI_STRING)&OriginName, "LogonUser API");
    RtlCopyMemory(Source.SourceName, "Advapi  ", sizeof(Source.SourceName));

    Status = STATUS_NO_MEMORY;
    if (AllocateLocallyUniqueId(&Source.SourceIdentifier))
    {
        Status = LsaLogonUser(Connection->LsaHandle,
                              &OriginName,
                              (SECURITY_LOGON_TYPE)dwLogonType,
                              Package,
                              LogonInfo,
                              InfoLength,
                              pTokenGroups,
                              &Source,
                              &Profile,
                              &ProfileLength,
                              &LogonId,
                              &Token,
                              pQuotaLimits,
                              &SubStatus);
    }

    SecureZeroMemory(LogonInfo, InfoLength);
    HeapFree(GetProcessHeap(), 0, LogonInfo);

    if (!NT_SUCCESS(Status))
    {
        /* Restrictions report the specific reason in the sub status */
        if (Status == STATUS_ACCOUNT_RESTRICTION)
            Status = SubStatus;

        TRACE("LsaLogonUser failed (Status 0x%08lx)\n", Status);
        return LogonFail(Status);
    }

    if (ppLogonSid != NULL)
    {
        LogonSid = LogonCopyLogonSid(Token);
        if (LogonSid == NULL)
        {
            if (Profile != NULL)
                LsaFreeReturnBuffer(Profile);

            CloseHandle(Token);
            return LogonFail(STATUS_NO_MEMORY);
        }

        *ppLogonSid = LogonSid;
    }

    if (ppProfileBuffer != NULL)
    {
        *ppProfileBuffer = Profile;
        *pdwProfileLength = ProfileLength;
    }
    else if (Profile != NULL)
    {
        LsaFreeReturnBuffer(Profile);
    }

    if (phToken != NULL)
        *phToken = Token;
    else
        CloseHandle(Token);

    return TRUE;
}
