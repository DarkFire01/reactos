/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS system libraries
 * FILE:        lib/advapi32/misc/logon.c
 * PURPOSE:     Logon functions
 * PROGRAMMER:  Eric Kohl
 */

#include <advapi32.h>
WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/* FUNCTIONS ***************************************************************/

/* Exported by kernel32 for advapi32, as on Windows */
BOOL
WINAPI
CreateProcessInternalW(
    _In_opt_ HANDLE hUserToken,
    _In_opt_ LPCWSTR lpApplicationName,
    _Inout_opt_ LPWSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCWSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOW lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation,
    _Out_opt_ PHANDLE hNewToken);

BOOL
WINAPI
CreateProcessInternalA(
    _In_opt_ HANDLE hUserToken,
    _In_opt_ LPCSTR lpApplicationName,
    _Inout_opt_ LPSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOA lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation,
    _Out_opt_ PHANDLE hNewToken);

/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
CreateProcessAsUserA(
    _In_opt_ HANDLE hToken,
    _In_opt_ LPCSTR lpApplicationName,
    _Inout_opt_ LPSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOA lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation)
{
    return CreateProcessInternalA(hToken,
                                  lpApplicationName,
                                  lpCommandLine,
                                  lpProcessAttributes,
                                  lpThreadAttributes,
                                  bInheritHandles,
                                  dwCreationFlags,
                                  lpEnvironment,
                                  lpCurrentDirectory,
                                  lpStartupInfo,
                                  lpProcessInformation,
                                  NULL);
}

/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
CreateProcessAsUserW(
    _In_opt_ HANDLE hToken,
    _In_opt_ LPCWSTR lpApplicationName,
    _Inout_opt_ LPWSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCWSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOW lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation)
{
    return CreateProcessInternalW(hToken,
                                  lpApplicationName,
                                  lpCommandLine,
                                  lpProcessAttributes,
                                  lpThreadAttributes,
                                  bInheritHandles,
                                  dwCreationFlags,
                                  lpEnvironment,
                                  lpCurrentDirectory,
                                  lpStartupInfo,
                                  lpProcessInformation,
                                  NULL);
}

/* Name MPR gives the logon notification and the MSV1_0 credential layout */
static const WCHAR LogonNotifyProvider[] = L"Windows NT Network Provider";
static const WCHAR LogonNotifyAuthType[] = L"MSV1_0:Interactive";
static const WCHAR LogonNotifyStation[] = L"SvcCtl";

typedef DWORD (WINAPI *PWNET_LOGON_NOTIFY)(LPCWSTR, PLUID, LPCWSTR, LPVOID,
                                           LPCWSTR, LPVOID, LPWSTR, LPVOID, LPWSTR *);

static PWNET_LOGON_NOTIFY LogonNotifyRoutine;
static LONG LogonNotifyLoaded;

static
PWNET_LOGON_NOTIFY
LogonGetMprNotify(VOID)
{
    HMODULE Mpr;

    if (InterlockedCompareExchange(&LogonNotifyLoaded, 1, 0) == 0)
    {
        Mpr = LoadLibraryExW(L"mpr.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (Mpr != NULL)
        {
            InterlockedExchangePointer((PVOID *)&LogonNotifyRoutine,
                                       (PVOID)GetProcAddress(Mpr, "WNetLogonNotify"));
        }
    }

    return LogonNotifyRoutine;
}

/**
 * @brief Returns the local account domain name in a buffer freed with LsaFreeMemory.
 */
static
BOOL
LogonGetAccountDomain(
    _Out_ PPOLICY_ACCOUNT_DOMAIN_INFO *DomainInfo)
{
    LSA_OBJECT_ATTRIBUTES ObjectAttributes;
    LSA_HANDLE PolicyHandle;
    NTSTATUS Status;

    RtlZeroMemory(&ObjectAttributes, sizeof(ObjectAttributes));

    Status = LsaOpenPolicy(NULL,
                           &ObjectAttributes,
                           POLICY_VIEW_LOCAL_INFORMATION,
                           &PolicyHandle);
    if (NT_SUCCESS(Status))
    {
        Status = LsaQueryInformationPolicy(PolicyHandle,
                                           PolicyAccountDomainInformation,
                                           (PVOID *)DomainInfo);
        LsaClose(PolicyHandle);
    }

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Hands the new logon and its credentials to the network providers.
 */
static
VOID
LogonNotifyNetworkProviders(
    _In_ LPCWSTR UserName,
    _In_opt_ LPCWSTR Domain,
    _In_opt_ LPCWSTR Password,
    _In_ HANDLE Token)
{
    PPOLICY_ACCOUNT_DOMAIN_INFO DomainInfo = NULL;
    MSV1_0_INTERACTIVE_LOGON PreviousInfo;
    PMSV1_0_INTERACTIVE_LOGON LogonInfo;
    PWNET_LOGON_NOTIFY LogonNotify;
    TOKEN_STATISTICS Statistics;
    UNICODE_STRING UserString;
    UNICODE_STRING DomainString;
    UNICODE_STRING PasswordString;
    LPWSTR LogonScripts = NULL;
    LUID LocalServiceLuid = LOCALSERVICE_LUID;
    LUID NetworkServiceLuid = NETWORKSERVICE_LUID;
    DWORD Length;
    ULONG InfoLength;
    PUCHAR Cursor;

    if (!GetTokenInformation(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Length))
        return;

    /* The service accounts carry no credentials worth passing on */
    if (RtlEqualLuid(&Statistics.AuthenticationId, &LocalServiceLuid) ||
        RtlEqualLuid(&Statistics.AuthenticationId, &NetworkServiceLuid))
    {
        return;
    }

    if (Domain != NULL && wcscmp(Domain, L".") == 0)
    {
        if (!LogonGetAccountDomain(&DomainInfo))
            return;

        DomainString = DomainInfo->DomainName;
    }
    else if (!NT_SUCCESS(RtlInitUnicodeStringEx(&DomainString, Domain)))
    {
        return;
    }

    if (!NT_SUCCESS(RtlInitUnicodeStringEx(&UserString, UserName)) ||
        !NT_SUCCESS(RtlInitUnicodeStringEx(&PasswordString, Password)))
    {
        goto done;
    }

    InfoLength = sizeof(*LogonInfo) + UserString.Length + DomainString.Length + PasswordString.Length;
    LogonInfo = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, InfoLength);
    if (LogonInfo == NULL)
        goto done;

    LogonInfo->MessageType = MsV1_0InteractiveLogon;
    Cursor = (PUCHAR)(LogonInfo + 1);

    LogonInfo->UserName.Buffer = (PWSTR)Cursor;
    LogonInfo->UserName.Length = UserString.Length;
    LogonInfo->UserName.MaximumLength = UserString.Length;
    RtlCopyMemory(Cursor, UserString.Buffer, UserString.Length);
    Cursor += UserString.Length;

    if (DomainString.Length != 0)
    {
        LogonInfo->LogonDomainName.Buffer = (PWSTR)Cursor;
        LogonInfo->LogonDomainName.Length = DomainString.Length;
        LogonInfo->LogonDomainName.MaximumLength = DomainString.Length;
        RtlCopyMemory(Cursor, DomainString.Buffer, DomainString.Length);
        Cursor += DomainString.Length;
    }

    if (PasswordString.Length != 0)
    {
        LogonInfo->Password.Buffer = (PWSTR)Cursor;
        LogonInfo->Password.Length = PasswordString.Length;
        LogonInfo->Password.MaximumLength = PasswordString.Length;
        RtlCopyMemory(Cursor, PasswordString.Buffer, PasswordString.Length);
    }

    LogonNotify = LogonGetMprNotify();
    if (LogonNotify != NULL)
    {
        PreviousInfo = *LogonInfo;
        if (LogonNotify(LogonNotifyProvider,
                        &Statistics.AuthenticationId,
                        LogonNotifyAuthType,
                        LogonInfo,
                        LogonNotifyAuthType,
                        &PreviousInfo,
                        (LPWSTR)LogonNotifyStation,
                        NULL,
                        &LogonScripts) == ERROR_SUCCESS &&
            LogonScripts != NULL)
        {
            LocalFree(LogonScripts);
        }
    }

    RtlSecureZeroMemory(LogonInfo, InfoLength);
    RtlFreeHeap(RtlGetProcessHeap(), 0, LogonInfo);

done:
    if (DomainInfo != NULL)
        LsaFreeMemory(DomainInfo);
}

static
BOOL
LogonUserCommonW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    HANDLE Token = NULL;

    if (!LogonUserExExW(lpszUsername,
                        lpszDomain,
                        lpszPassword,
                        dwLogonType,
                        dwLogonProvider,
                        NULL,
                        &Token,
                        ppLogonSid,
                        ppProfileBuffer,
                        pdwProfileLength,
                        pQuotaLimits))
    {
        return FALSE;
    }

    /* Network, service and virtual logons are not reported to MPR */
    if (dwLogonProvider != LOGON32_PROVIDER_VIRTUAL &&
        dwLogonType != LOGON32_LOGON_NETWORK &&
        dwLogonType != LOGON32_LOGON_SERVICE)
    {
        LogonNotifyNetworkProviders(lpszUsername, lpszDomain, lpszPassword, Token);
    }

    if (phToken != NULL)
        *phToken = Token;
    else
        CloseHandle(Token);

    return TRUE;
}

static
BOOL
LogonUserCommonA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    UNICODE_STRING UserName = { 0 };
    UNICODE_STRING Domain = { 0 };
    UNICODE_STRING Password = { 0 };
    ANSI_STRING Source;
    NTSTATUS Status;
    BOOL Result = FALSE;

    RtlInitAnsiString(&Source, lpszUsername);
    Status = RtlAnsiStringToUnicodeString(&UserName, &Source, TRUE);
    if (NT_SUCCESS(Status))
    {
        RtlInitAnsiString(&Source, lpszDomain);
        Status = RtlAnsiStringToUnicodeString(&Domain, &Source, TRUE);
    }

    if (NT_SUCCESS(Status))
    {
        RtlInitAnsiString(&Source, lpszPassword);
        Status = RtlAnsiStringToUnicodeString(&Password, &Source, TRUE);
    }

    if (NT_SUCCESS(Status))
    {
        Result = LogonUserCommonW(UserName.Buffer,
                                  Domain.Buffer,
                                  Password.Buffer,
                                  dwLogonType,
                                  dwLogonProvider,
                                  phToken,
                                  ppLogonSid,
                                  ppProfileBuffer,
                                  pdwProfileLength,
                                  pQuotaLimits);
    }
    else
    {
        SetLastError(RtlNtStatusToDosError(Status));
    }

    if (UserName.Buffer != NULL)
        RtlFreeUnicodeString(&UserName);

    if (Domain.Buffer != NULL)
        RtlFreeUnicodeString(&Domain);

    if (Password.Buffer != NULL)
    {
        RtlSecureZeroMemory(Password.Buffer, Password.Length);
        RtlFreeUnicodeString(&Password);
    }

    return Result;
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken)
{
    *phToken = NULL;

    return LogonUserCommonA(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            NULL,
                            NULL,
                            NULL,
                            NULL);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    return LogonUserCommonA(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            ppLogonSid,
                            ppProfileBuffer,
                            pdwProfileLength,
                            pQuotaLimits);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken)
{
    *phToken = NULL;

    return LogonUserCommonW(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            NULL,
                            NULL,
                            NULL,
                            NULL);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    return LogonUserCommonW(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            ppLogonSid,
                            ppProfileBuffer,
                            pdwProfileLength,
                            pQuotaLimits);
}

/* EOF */
