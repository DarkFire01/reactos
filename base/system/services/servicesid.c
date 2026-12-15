/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Per-service SIDs, service logon tokens and required privileges
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "services.h"

#include <winnls.h>
#include <ndk/sefuncs.h>
#include <strsafe.h>

#define NDEBUG
#include <debug.h>


/* TYPES ********************************************************************/

/* Service SIDs that go into the token of one service process */
typedef struct _SCM_HOST_SIDS
{
    PSID *ppSids;
    DWORD dwCount;
    DWORD dwCapacity;
    DWORD dwOwnIndex;
    BOOL bAllHaveSids;
    BOOL bRestricted;
    BOOL bOwnAlias;
    BOOL bUniquified;
} SCM_HOST_SIDS, *PSCM_HOST_SIDS;

/* Public LsaManageSidNameMapping types, which the SDK ntsecapi.h does not carry */
typedef enum _LSA_SID_NAME_MAPPING_OPERATION_TYPE
{
    LsaSidNameMappingOperation_Add,
    LsaSidNameMappingOperation_Remove,
    LsaSidNameMappingOperation_AddMultiple
} LSA_SID_NAME_MAPPING_OPERATION_TYPE;

typedef struct _LSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT
{
    UNICODE_STRING DomainName;
    UNICODE_STRING AccountName;
    PSID Sid;
    ULONG Flags;
} LSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT, *PLSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT;

typedef struct _LSA_SID_NAME_MAPPING_OPERATION_REMOVE_INPUT
{
    UNICODE_STRING DomainName;
    UNICODE_STRING AccountName;
} LSA_SID_NAME_MAPPING_OPERATION_REMOVE_INPUT, *PLSA_SID_NAME_MAPPING_OPERATION_REMOVE_INPUT;

typedef struct _LSA_SID_NAME_MAPPING_OPERATION_ADD_MULTIPLE_INPUT
{
    ULONG Count;
    PLSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT Mappings;
} LSA_SID_NAME_MAPPING_OPERATION_ADD_MULTIPLE_INPUT, *PLSA_SID_NAME_MAPPING_OPERATION_ADD_MULTIPLE_INPUT;

NTSTATUS
NTAPI
LsaManageSidNameMapping(
    _In_ LSA_SID_NAME_MAPPING_OPERATION_TYPE OpType,
    _In_ PVOID OpInput,
    _Out_ PVOID *OpOutput);

NTSTATUS
NTAPI
LsaFreeMemory(
    _In_opt_ PVOID Buffer);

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
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits);


/* GLOBALS ******************************************************************/

/* Most service SIDs a single service process token may carry */
#define SCM_MAX_HOST_SIDS               1024

#define SCM_SERVICE_GROUP_ATTRIBUTES    (SE_GROUP_OWNER | SE_GROUP_ENABLED_BY_DEFAULT)
#define SCM_FIXED_GROUP_ATTRIBUTES      (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED)

#define SCM_RESTRICTED_SERVICES_RID     99
#define SCM_UNIQUIFIED_SERVICE_RID      97

/* Longest service name in characters */
#define SCM_MAX_SERVICE_NAME            256

static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

static const WCHAR NtServiceDomain[] = L"NT SERVICE";
static const WCHAR RestrictedServicesDomain[] = L"RESTRICTED SERVICES";


/* FUNCTIONS ****************************************************************/

/**
 * @brief
 * Reads ServiceSidType. Anything but none, unrestricted or restricted counts as none.
 */
DWORD
ScmReadServiceSidType(
    _In_ HKEY hServiceKey,
    _Out_ PDWORD pdwSidType)
{
    DWORD dwSize = sizeof(*pdwSidType);
    DWORD dwError;

    *pdwSidType = SERVICE_SID_TYPE_NONE;

    dwError = RegQueryValueExW(hServiceKey,
                               L"ServiceSidType",
                               NULL,
                               NULL,
                               (LPBYTE)pdwSidType,
                               &dwSize);
    if (dwError != ERROR_SUCCESS)
        *pdwSidType = SERVICE_SID_TYPE_NONE;

    if (*pdwSidType != SERVICE_SID_TYPE_UNRESTRICTED &&
        *pdwSidType != SERVICE_SID_TYPE_RESTRICTED)
    {
        *pdwSidType = SERVICE_SID_TYPE_NONE;
    }

    return dwError;
}


BOOL
ScmHasRequiredPrivileges(
    _In_ HKEY hServiceKey)
{
    DWORD dwSize = 0;

    RegQueryValueExW(hServiceKey,
                     L"RequiredPrivileges",
                     NULL,
                     NULL,
                     NULL,
                     &dwSize);

    return (dwSize != 0);
}


/**
 * @brief
 * Reads OriginalServiceName, which names the service SID in place of the
 * service name, and for a service with a SID type its Alias, which adds a
 * second service SID. An original name that is no valid service name fails.
 */
DWORD
ScmReadServiceSidNames(
    _In_ HKEY hServiceKey,
    _In_ DWORD dwSidType,
    _Outptr_result_maybenull_ PWSTR *ppszOriginalName,
    _Outptr_result_maybenull_ PWSTR *ppszAliasName)
{
    PWSTR pszName = NULL;
    SIZE_T cchName;
    DWORD dwError;

    *ppszOriginalName = NULL;
    *ppszAliasName = NULL;

    dwError = ScmReadString(hServiceKey, L"OriginalServiceName", &pszName);
    if (dwError == ERROR_SUCCESS)
    {
        cchName = wcslen(pszName);
        if (cchName == 0 || cchName > SCM_MAX_SERVICE_NAME ||
            wcschr(pszName, L'\\') != NULL || wcschr(pszName, L'/') != NULL)
        {
            HeapFree(GetProcessHeap(), 0, pszName);
            return ERROR_INVALID_PARAMETER;
        }

        *ppszOriginalName = pszName;
    }
    else if (dwError != ERROR_FILE_NOT_FOUND)
    {
        return dwError;
    }

    if (dwSidType != SERVICE_SID_TYPE_NONE &&
        ScmReadString(hServiceKey, L"Alias", &pszName) == ERROR_SUCCESS)
    {
        *ppszAliasName = pszName;
    }

    return ERROR_SUCCESS;
}


/**
 * @brief
 * Creates NT SERVICE\<pszServiceName> in a buffer the caller frees with LocalFree.
 */
static
DWORD
ScmCreateServiceSid(
    _In_ PCWSTR pszServiceName,
    _Outptr_ PSID *ppSid)
{
    UNICODE_STRING ServiceName;
    ULONG SidLength = 0;
    PSID pSid;
    NTSTATUS Status;

    *ppSid = NULL;

    RtlInitUnicodeString(&ServiceName, pszServiceName);

    Status = RtlCreateServiceSid(&ServiceName, NULL, &SidLength);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return ERROR_INVALID_PARAMETER;

    pSid = LocalAlloc(LPTR, SidLength);
    if (pSid == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Status = RtlCreateServiceSid(&ServiceName, pSid, &SidLength);
    if (!NT_SUCCESS(Status))
    {
        LocalFree(pSid);
        return RtlNtStatusToDosError(Status);
    }

    *ppSid = pSid;
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Fills pBuffer with a SID made of one authority byte and one RID.
 */
static
PSID
ScmInitSid(
    _Out_writes_bytes_(SECURITY_MAX_SID_SIZE) PVOID pBuffer,
    _In_ BYTE Authority,
    _In_ DWORD dwRid)
{
    SID_IDENTIFIER_AUTHORITY IdentifierAuthority = {{0, 0, 0, 0, 0, Authority}};

    RtlInitializeSid(pBuffer, &IdentifierAuthority, 1);
    *RtlSubAuthoritySid(pBuffer, 0) = dwRid;

    return pBuffer;
}


/**
 * @brief
 * Returns token information in a buffer the caller frees with HeapFree.
 */
static
DWORD
ScmGetTokenInformation(
    _In_ HANDLE hToken,
    _In_ TOKEN_INFORMATION_CLASS InfoClass,
    _Outptr_ PVOID *ppInfo)
{
    DWORD dwLength = 0;
    PVOID pInfo;

    *ppInfo = NULL;

    if (GetTokenInformation(hToken, InfoClass, NULL, 0, &dwLength) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        return ERROR_INVALID_PARAMETER;
    }

    pInfo = HeapAlloc(GetProcessHeap(), 0, dwLength);
    if (pInfo == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!GetTokenInformation(hToken, InfoClass, pInfo, dwLength, &dwLength))
    {
        HeapFree(GetProcessHeap(), 0, pInfo);
        return GetLastError();
    }

    *ppInfo = pInfo;
    return ERROR_SUCCESS;
}


static
BOOL
ScmIsSidInToken(
    _In_ HANDLE hToken,
    _In_ PSID pSid)
{
    PTOKEN_GROUPS pGroups;
    BOOL bFound = FALSE;
    DWORD i;

    if (ScmGetTokenInformation(hToken, TokenGroups, (PVOID *)&pGroups) != ERROR_SUCCESS)
        return FALSE;

    for (i = 0; i < pGroups->GroupCount; i++)
    {
        if (EqualSid(pGroups->Groups[i].Sid, pSid))
        {
            bFound = TRUE;
            break;
        }
    }

    HeapFree(GetProcessHeap(), 0, pGroups);
    return bFound;
}


/**
 * @brief
 * Returns the name the service SID of pService is made from.
 */
PCWSTR
ScmGetServiceSidName(
    _In_ PSERVICE pService)
{
    return (pService->pszOriginalName != NULL) ? pService->pszOriginalName : pService->lpServiceName;
}


/**
 * @brief
 * Tells whether pOther runs in the process of pszImagePath, judged by its ImagePath.
 * A service that already runs in some process is hosted there and not here.
 */
static
BOOL
ScmIsCohostedService(
    _In_ PSERVICE pService,
    _In_ PCWSTR pszImagePath,
    _In_ PSERVICE pOther)
{
    PWSTR pszOtherPath = NULL;
    HKEY hServiceKey;
    BOOL bCohosted = FALSE;

    if (pOther == pService)
        return TRUE;

    if (pOther->lpImage != NULL)
        return FALSE;

    if (ScmOpenServiceKey(pOther->lpServiceName, KEY_READ, &hServiceKey) != ERROR_SUCCESS)
        return FALSE;

    if (ScmReadString(hServiceKey, L"ImagePath", &pszOtherPath) == ERROR_SUCCESS)
    {
        bCohosted = (_wcsicmp(pszOtherPath, pszImagePath) == 0);
        HeapFree(GetProcessHeap(), 0, pszOtherPath);
    }

    RegCloseKey(hServiceKey);
    return bCohosted;
}


static
BOOL
ScmIsShareProcessService(
    _In_ PSERVICE pService)
{
    DWORD dwType = pService->Status.dwServiceType & SERVICE_WIN32;

    return (dwType == SERVICE_WIN32_SHARE_PROCESS);
}


static
BOOL
ScmIsVirtualAccountName(
    _In_opt_ PCWSTR pszAccountName)
{
    return (pszAccountName != NULL && _wcsnicmp(pszAccountName, NtServiceDomain, 10) == 0);
}


static
VOID
ScmFreeHostSids(
    _Inout_ PSCM_HOST_SIDS pHostSids)
{
    DWORD i;

    if (pHostSids->ppSids == NULL)
        return;

    for (i = 0; i < pHostSids->dwCount; i++)
        LocalFree(pHostSids->ppSids[i]);

    HeapFree(GetProcessHeap(), 0, pHostSids->ppSids);
    pHostSids->ppSids = NULL;
    pHostSids->dwCount = 0;
}


static
DWORD
ScmAppendHostSid(
    _Inout_ PSCM_HOST_SIDS pHostSids,
    _In_ PCWSTR pszSidName)
{
    PSID *ppNewSids;
    DWORD dwCapacity;
    DWORD dwError;

    if (pHostSids->dwCount >= SCM_MAX_HOST_SIDS)
        return ERROR_TOO_MANY_SIDS;

    if (pHostSids->dwCount == pHostSids->dwCapacity)
    {
        dwCapacity = (pHostSids->dwCapacity == 0) ? 8 : pHostSids->dwCapacity * 2;

        if (pHostSids->ppSids == NULL)
            ppNewSids = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwCapacity * sizeof(PSID));
        else
            ppNewSids = HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pHostSids->ppSids, dwCapacity * sizeof(PSID));

        if (ppNewSids == NULL)
            return ERROR_NOT_ENOUGH_MEMORY;

        pHostSids->ppSids = ppNewSids;
        pHostSids->dwCapacity = dwCapacity;
    }

    dwError = ScmCreateServiceSid(pszSidName, &pHostSids->ppSids[pHostSids->dwCount]);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    pHostSids->dwCount++;
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Appends the SID of pService and, when it has one, the SID of its alias.
 */
static
DWORD
ScmAppendServiceSids(
    _Inout_ PSCM_HOST_SIDS pHostSids,
    _In_ PSERVICE pService)
{
    DWORD dwError;

    dwError = ScmAppendHostSid(pHostSids, ScmGetServiceSidName(pService));
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (pService->pszAliasName != NULL)
        dwError = ScmAppendHostSid(pHostSids, pService->pszAliasName);

    return dwError;
}


/**
 * @brief
 * Collects the SIDs of every service with a SID type that the process of
 * pszImagePath can host. A restricted token needs every one of them restricted.
 */
static
DWORD
ScmCollectHostSids(
    _In_ PSERVICE pService,
    _In_ PCWSTR pszImagePath,
    _Out_ PSCM_HOST_SIDS pHostSids)
{
    PLIST_ENTRY ServiceEntry;
    PSERVICE pOther;
    DWORD dwRestrictedCount = 0;
    DWORD dwError;

    ZeroMemory(pHostSids, sizeof(*pHostSids));

    pHostSids->bAllHaveSids = (pService->dwServiceSidType != SERVICE_SID_TYPE_NONE);
    pHostSids->bOwnAlias = (pHostSids->bAllHaveSids && pService->pszAliasName != NULL);
    pHostSids->bUniquified = (pService->pszOriginalName != NULL);

    if (!ScmIsShareProcessService(pService))
    {
        if (!pHostSids->bAllHaveSids)
            return ERROR_SUCCESS;

        dwError = ScmAppendServiceSids(pHostSids, pService);
        if (dwError != ERROR_SUCCESS)
            goto fail;

        pHostSids->bRestricted = (pService->dwServiceSidType == SERVICE_SID_TYPE_RESTRICTED);
        return ERROR_SUCCESS;
    }

    for (ServiceEntry = ServiceListHead.Flink;
         ServiceEntry != &ServiceListHead;
         ServiceEntry = ServiceEntry->Flink)
    {
        pOther = CONTAINING_RECORD(ServiceEntry, SERVICE, ServiceListEntry);

        if (pOther != pService)
        {
            if (pOther->dwServiceSidType == SERVICE_SID_TYPE_NONE && !pHostSids->bAllHaveSids)
                continue;

            if (!ScmIsShareProcessService(pOther) ||
                !ScmIsCohostedService(pService, pszImagePath, pOther))
            {
                continue;
            }

            if (pService->dwServiceSidType == SERVICE_SID_TYPE_RESTRICTED &&
                pOther->dwServiceSidType != SERVICE_SID_TYPE_RESTRICTED)
            {
                DPRINT1("%S cannot share a restricted process with %S\n",
                        pOther->lpServiceName, pService->lpServiceName);
                dwError = ERROR_INCOMPATIBLE_SERVICE_SID_TYPE;
                goto fail;
            }
        }

        if (pOther->dwServiceSidType == SERVICE_SID_TYPE_NONE)
        {
            pHostSids->bAllHaveSids = FALSE;
            continue;
        }

        if (pOther->dwServiceSidType == SERVICE_SID_TYPE_RESTRICTED)
        {
            dwRestrictedCount++;
            if (pOther->pszAliasName != NULL)
                dwRestrictedCount++;
        }

        if (pOther == pService)
            pHostSids->dwOwnIndex = pHostSids->dwCount;

        dwError = ScmAppendServiceSids(pHostSids, pOther);
        if (dwError != ERROR_SUCCESS)
            goto fail;
    }

    pHostSids->bRestricted = (pHostSids->dwCount != 0 &&
                              pHostSids->dwCount == dwRestrictedCount &&
                              pHostSids->bAllHaveSids);
    return ERROR_SUCCESS;

fail:
    ScmFreeHostSids(pHostSids);
    return dwError;
}


/**
 * @brief
 * Builds the groups handed to the service logon: the service SIDs, a new logon
 * SID, LOCAL, WRITE RESTRICTED for a restricted token and the uniquified
 * service group for a service that runs under its original name. Only the SIDs
 * of the starting service are enabled, the service dispatcher enables the others.
 */
static
DWORD
ScmBuildServiceTokenGroups(
    _In_ PSCM_HOST_SIDS pHostSids,
    _In_ PSID pLocalSid,
    _In_ PSID pWriteRestrictedSid,
    _In_ PSID pUniquifiedSid,
    _Outptr_ PTOKEN_GROUPS *ppGroups,
    _Outptr_ PSID *ppLogonSid)
{
    PTOKEN_GROUPS pGroups;
    PSID pLogonSid = NULL;
    DWORD dwGroupCount;
    DWORD i;
    LUID LogonId;

    *ppGroups = NULL;
    *ppLogonSid = NULL;

    if (pHostSids->dwCount > SCM_MAX_HOST_SIDS)
        return ERROR_TOO_MANY_SIDS;

    if (!AllocateLocallyUniqueId(&LogonId))
        return GetLastError();

    if (!AllocateAndInitializeSid(&NtAuthority,
                                  SECURITY_LOGON_IDS_RID_COUNT,
                                  SECURITY_LOGON_IDS_RID,
                                  (DWORD)LogonId.HighPart,
                                  LogonId.LowPart,
                                  0, 0, 0, 0, 0,
                                  &pLogonSid))
    {
        return GetLastError();
    }

    dwGroupCount = pHostSids->dwCount + 4;

    pGroups = HeapAlloc(GetProcessHeap(),
                        HEAP_ZERO_MEMORY,
                        FIELD_OFFSET(TOKEN_GROUPS, Groups[dwGroupCount]));
    if (pGroups == NULL)
    {
        FreeSid(pLogonSid);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    for (i = 0; i < pHostSids->dwCount; i++)
    {
        pGroups->Groups[i].Sid = pHostSids->ppSids[i];
        pGroups->Groups[i].Attributes = SCM_SERVICE_GROUP_ATTRIBUTES;
        if (i == pHostSids->dwOwnIndex ||
            (pHostSids->bOwnAlias && i == pHostSids->dwOwnIndex + 1))
        {
            pGroups->Groups[i].Attributes |= SE_GROUP_ENABLED;
        }
    }

    pGroups->Groups[i].Sid = pLogonSid;
    pGroups->Groups[i].Attributes = SCM_FIXED_GROUP_ATTRIBUTES | SE_GROUP_LOGON_ID;
    if (pHostSids->bAllHaveSids)
        pGroups->Groups[i].Attributes |= SE_GROUP_OWNER;
    i++;

    pGroups->Groups[i].Sid = pLocalSid;
    pGroups->Groups[i].Attributes = SCM_FIXED_GROUP_ATTRIBUTES;
    i++;

    if (pHostSids->bRestricted)
    {
        pGroups->Groups[i].Sid = pWriteRestrictedSid;
        pGroups->Groups[i].Attributes = SCM_FIXED_GROUP_ATTRIBUTES;
        i++;
    }

    if (pHostSids->bUniquified)
    {
        pGroups->Groups[i].Sid = pUniquifiedSid;
        pGroups->Groups[i].Attributes = SCM_FIXED_GROUP_ATTRIBUTES;
        i++;
    }

    pGroups->GroupCount = i;

    *ppGroups = pGroups;
    *ppLogonSid = pLogonSid;
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Gives new objects of the service process a DACL of SYSTEM, OWNER RIGHTS
 * (read control) and the service SIDs.
 */
static
DWORD
ScmAdjustTokenDefaultDacl(
    _In_ HANDLE hToken,
    _In_ PSCM_HOST_SIDS pHostSids)
{
    ULONG SystemSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG OwnerRightsSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    TOKEN_DEFAULT_DACL DefaultDacl;
    PSID pSystemSid;
    PSID pOwnerRightsSid;
    PACL pAcl;
    DWORD dwAclSize;
    DWORD dwError = ERROR_SUCCESS;
    DWORD i;

    pSystemSid = ScmInitSid(SystemSidBuffer, 5, SECURITY_LOCAL_SYSTEM_RID);
    pOwnerRightsSid = ScmInitSid(OwnerRightsSidBuffer, 3, SECURITY_CREATOR_OWNER_RIGHTS_RID);

    dwAclSize = sizeof(ACL) +
                2 * FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
                GetLengthSid(pSystemSid) +
                GetLengthSid(pOwnerRightsSid);

    for (i = 0; i < pHostSids->dwCount; i++)
    {
        dwAclSize += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
                     GetLengthSid(pHostSids->ppSids[i]);
    }

    pAcl = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwAclSize);
    if (pAcl == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!InitializeAcl(pAcl, dwAclSize, ACL_REVISION) ||
        !AddAccessAllowedAce(pAcl, ACL_REVISION, GENERIC_ALL, pSystemSid) ||
        !AddAccessAllowedAce(pAcl, ACL_REVISION, READ_CONTROL, pOwnerRightsSid))
    {
        dwError = GetLastError();
        goto done;
    }

    for (i = 0; i < pHostSids->dwCount; i++)
    {
        if (!AddAccessAllowedAce(pAcl, ACL_REVISION, GENERIC_ALL, pHostSids->ppSids[i]))
        {
            dwError = GetLastError();
            goto done;
        }
    }

    DefaultDacl.DefaultDacl = pAcl;
    if (!SetTokenInformation(hToken, TokenDefaultDacl, &DefaultDacl, sizeof(DefaultDacl)))
    {
        dwError = GetLastError();

        /* A token without room for the DACL keeps its own */
        if (dwError == ERROR_ALLOTTED_SPACE_EXCEEDED)
            dwError = ERROR_SUCCESS;
    }

done:
    HeapFree(GetProcessHeap(), 0, pAcl);
    return dwError;
}


/**
 * @brief
 * Makes a write restricted copy of hToken. Writes then need the service SIDs,
 * Everyone, the logon SID or WRITE RESTRICTED to be granted.
 */
static
DWORD
ScmMakeTokenWriteRestricted(
    _In_ HANDLE hToken,
    _In_ PSCM_HOST_SIDS pHostSids,
    _In_ PSID pLogonSid,
    _In_ PSID pWriteRestrictedSid,
    _Out_ PHANDLE phRestricted)
{
    ULONG WorldSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    PTOKEN_GROUPS pRestrictedSids;
    DWORD dwCount = pHostSids->dwCount + 3;
    DWORD i;
    NTSTATUS Status;

    *phRestricted = NULL;

    pRestrictedSids = HeapAlloc(GetProcessHeap(),
                                HEAP_ZERO_MEMORY,
                                FIELD_OFFSET(TOKEN_GROUPS, Groups[dwCount]));
    if (pRestrictedSids == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    for (i = 0; i < pHostSids->dwCount; i++)
        pRestrictedSids->Groups[i].Sid = pHostSids->ppSids[i];

    pRestrictedSids->Groups[i++].Sid = ScmInitSid(WorldSidBuffer, 1, SECURITY_WORLD_RID);
    pRestrictedSids->Groups[i++].Sid = pLogonSid;
    pRestrictedSids->Groups[i++].Sid = pWriteRestrictedSid;
    pRestrictedSids->GroupCount = i;

    Status = NtFilterToken(hToken,
                           WRITE_RESTRICTED,
                           NULL,
                           NULL,
                           pRestrictedSids,
                           phRestricted);

    HeapFree(GetProcessHeap(), 0, pRestrictedSids);

    if (!NT_SUCCESS(Status))
    {
        *phRestricted = NULL;
        return RtlNtStatusToDosError(Status);
    }

    return ERROR_SUCCESS;
}


/**
 * @brief
 * Logs on the account of a service. Built in accounts need no password, a
 * virtual NT SERVICE account must carry the name of the service and others
 * keep their password in the _SC_ secret of the service.
 */
static
DWORD
ScmLogonServiceAccount(
    _In_ PSERVICE pService,
    _In_ PCWSTR pszAccountName,
    _In_opt_ PTOKEN_GROUPS pGroups,
    _Out_ PHANDLE phToken,
    _Outptr_opt_result_maybenull_ PSID *ppLogonSid)
{
    WCHAR szError[16];
    PCWSTR lpLogStrings[3];
    PWSTR pszAccount = NULL;
    PWSTR pszPassword = NULL;
    PWSTR pszSeparator;
    SIZE_T cchAccount;
    SIZE_T cchPassword;
    DWORD dwProvider = LOGON32_PROVIDER_DEFAULT;
    DWORD dwError = ERROR_SUCCESS;

    *phToken = NULL;
    if (ppLogonSid != NULL)
        *ppLogonSid = NULL;

    if (_wcsnicmp(pszAccountName, L"NT AUTHORITY", 12) != 0)
    {
        if (*pszAccountName == UNICODE_NULL || *pszAccountName == L'\\')
            return ERROR_SERVICE_LOGON_FAILED;

        if (wcschr(pszAccountName, L'\\') != NULL && ScmIsVirtualAccountName(pszAccountName))
        {
            /* NT SERVICE\x is only valid as the account of service x */
            if (_wcsicmp(pszAccountName + 11, pService->lpServiceName) != 0)
            {
                DPRINT1("Virtual account %S does not belong to %S\n",
                        pszAccountName, pService->lpServiceName);
                return ERROR_SERVICE_LOGON_FAILED;
            }

            dwProvider = LOGON32_PROVIDER_VIRTUAL;
        }
        else
        {
            cchPassword = wcslen(pService->lpServiceName) + 5;
            pszPassword = HeapAlloc(GetProcessHeap(), 0, cchPassword * sizeof(WCHAR));
            if (pszPassword == NULL)
                return ERROR_SERVICE_LOGON_FAILED;

            StringCchCopyW(pszPassword, cchPassword, L"_SC_");
            StringCchCatW(pszPassword, cchPassword, pService->lpServiceName);
        }
    }

    cchAccount = wcslen(pszAccountName) + 1;
    pszAccount = HeapAlloc(GetProcessHeap(), 0, cchAccount * sizeof(WCHAR));
    if (pszAccount == NULL)
    {
        dwError = ERROR_SERVICE_LOGON_FAILED;
        goto done;
    }

    StringCchCopyW(pszAccount, cchAccount, pszAccountName);

    pszSeparator = wcsrchr(pszAccount, L'\\');
    if (pszSeparator == NULL)
    {
        dwError = ERROR_INVALID_SERVICE_ACCOUNT;
        goto done;
    }

    *pszSeparator = UNICODE_NULL;

    if (!LogonUserExExW(pszSeparator + 1,
                        pszAccount,
                        pszPassword,
                        LOGON32_LOGON_SERVICE,
                        dwProvider,
                        pGroups,
                        phToken,
                        ppLogonSid,
                        NULL,
                        NULL,
                        NULL))
    {
        dwError = GetLastError();
        *phToken = NULL;

        DPRINT1("Logon of %S for %S failed (Error %lu)\n",
                pszAccountName, pService->lpServiceName, dwError);

        StringCchPrintfW(szError, ARRAYSIZE(szError), L"%lu", dwError);
        lpLogStrings[0] = pService->lpServiceName;
        lpLogStrings[1] = pszAccountName;
        lpLogStrings[2] = szError;
        ScmLogEvent((dwError == ERROR_LOGON_TYPE_NOT_GRANTED) ?
                        EVENT_SERVICE_LOGON_TYPE_NOT_GRANTED : EVENT_FIRST_LOGON_FAILED_II,
                    EVENTLOG_ERROR_TYPE,
                    3,
                    lpLogStrings);

        dwError = ERROR_SERVICE_LOGON_FAILED;
    }

done:
    if (pszAccount != NULL)
        HeapFree(GetProcessHeap(), 0, pszAccount);

    if (pszPassword != NULL)
        HeapFree(GetProcessHeap(), 0, pszPassword);

    return dwError;
}


/**
 * @brief
 * Logs on the account of a new service process. The token holds the SIDs of
 * every service the process can host. A LocalSystem process without service
 * SIDs keeps running with the SCM token and gets no logon.
 */
DWORD
ScmLogonServiceImage(
    _In_ PSERVICE pService,
    _Inout_ PSERVICE_IMAGE pImage,
    _In_ BOOL bLocalSystem)
{
    ULONG LocalSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG WriteRestrictedSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG UniquifiedSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    SCM_HOST_SIDS HostSids;
    PTOKEN_GROUPS pGroups = NULL;
    PSID pGroupLogonSid = NULL;
    PSID pLogonSid = NULL;
    PSID pWriteRestrictedSid;
    HANDLE hToken = NULL;
    HANDLE hRestricted = NULL;
    DWORD dwError;

    dwError = ScmCollectHostSids(pService, pImage->pszImagePath, &HostSids);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Collecting the service SIDs of %S failed (Error %lu)\n",
                pService->lpServiceName, dwError);
        return dwError;
    }

    if (bLocalSystem && HostSids.dwCount == 0 && !HostSids.bUniquified)
        return ERROR_SUCCESS;

    pWriteRestrictedSid = ScmInitSid(WriteRestrictedSidBuffer, 5, SECURITY_WRITE_RESTRICTED_CODE_RID);

    if (HostSids.dwCount != 0 || HostSids.bUniquified)
    {
        dwError = ScmBuildServiceTokenGroups(&HostSids,
                                             ScmInitSid(LocalSidBuffer, 2, SECURITY_LOCAL_RID),
                                             pWriteRestrictedSid,
                                             ScmInitSid(UniquifiedSidBuffer, 5, SCM_UNIQUIFIED_SERVICE_RID),
                                             &pGroups,
                                             &pGroupLogonSid);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("Building the token groups of %S failed (Error %lu)\n",
                    pService->lpServiceName, dwError);
            dwError = ERROR_SERVICE_LOGON_FAILED;
            goto done;
        }
    }

    dwError = ScmLogonServiceAccount(pService,
                                     bLocalSystem ? L"NT AUTHORITY\\SYSTEM" : pImage->pszAccountName,
                                     pGroups,
                                     &hToken,
                                     &pLogonSid);
    if (dwError != ERROR_SUCCESS)
        goto done;

    if (HostSids.bAllHaveSids)
    {
        dwError = ScmAdjustTokenDefaultDacl(hToken, &HostSids);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("Setting the default DACL for %S failed (Error %lu)\n",
                    pService->lpServiceName, dwError);
            dwError = ERROR_SERVICE_LOGON_FAILED;
            goto done;
        }
    }

    if (HostSids.bRestricted)
    {
        dwError = ScmMakeTokenWriteRestricted(hToken,
                                              &HostSids,
                                              (pLogonSid != NULL) ? pLogonSid : pGroupLogonSid,
                                              pWriteRestrictedSid,
                                              &hRestricted);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("Restricting the token of %S failed (Error %lu)\n",
                    pService->lpServiceName, dwError);
            dwError = ERROR_SERVICE_LOGON_FAILED;
            goto done;
        }

        CloseHandle(hToken);
        hToken = hRestricted;
    }

    pImage->hToken = hToken;
    pImage->pLogonSid = pLogonSid;
    pImage->bRestrictedToken = HostSids.bRestricted;
    hToken = NULL;
    pLogonSid = NULL;

done:
    if (hToken != NULL)
        CloseHandle(hToken);

    if (pLogonSid != NULL)
        LocalFree(pLogonSid);

    if (pGroupLogonSid != NULL)
        FreeSid(pGroupLogonSid);

    if (pGroups != NULL)
        HeapFree(GetProcessHeap(), 0, pGroups);

    ScmFreeHostSids(&HostSids);
    return dwError;
}


/**
 * @brief
 * Logs on the account of a service that joins a running process and throws
 * the token away, so a bad account or password fails the start.
 */
static
DWORD
ScmValidateServiceLogon(
    _In_ PSERVICE pService,
    _In_ PCWSTR pszAccountName)
{
    ULONG LocalSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG WriteRestrictedSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG UniquifiedSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    SCM_HOST_SIDS HostSids;
    PTOKEN_GROUPS pGroups = NULL;
    PSID pGroupLogonSid = NULL;
    HANDLE hToken = NULL;
    DWORD dwError;

    ZeroMemory(&HostSids, sizeof(HostSids));
    HostSids.bUniquified = (pService->pszOriginalName != NULL);

    if (HostSids.bUniquified)
    {
        dwError = ScmBuildServiceTokenGroups(&HostSids,
                                             ScmInitSid(LocalSidBuffer, 2, SECURITY_LOCAL_RID),
                                             ScmInitSid(WriteRestrictedSidBuffer, 5, SECURITY_WRITE_RESTRICTED_CODE_RID),
                                             ScmInitSid(UniquifiedSidBuffer, 5, SCM_UNIQUIFIED_SERVICE_RID),
                                             &pGroups,
                                             &pGroupLogonSid);
        if (dwError != ERROR_SUCCESS)
            return ERROR_SERVICE_LOGON_FAILED;
    }

    dwError = ScmLogonServiceAccount(pService, pszAccountName, pGroups, &hToken, NULL);
    if (hToken != NULL)
        CloseHandle(hToken);

    if (pGroupLogonSid != NULL)
        FreeSid(pGroupLogonSid);

    if (pGroups != NULL)
        HeapFree(GetProcessHeap(), 0, pGroups);

    return dwError;
}


/**
 * @brief
 * Tells whether a buffer of cbList bytes is a double terminated wide list.
 */
static
BOOL
ScmIsValidMultiSz(
    _In_reads_bytes_opt_(cbList) PCWSTR pszList,
    _In_ DWORD cbList)
{
    DWORD cchList = cbList / sizeof(WCHAR);

    if (pszList == NULL || (cbList & 1) || cbList < 2 * sizeof(WCHAR))
        return FALSE;

    return (pszList[cchList - 1] == UNICODE_NULL && pszList[cchList - 2] == UNICODE_NULL);
}


/**
 * @brief
 * Reads RequiredPrivileges from a service key as a double terminated list of
 * known privilege names. The list is NULL when the value is missing.
 */
DWORD
ScmQueryRequiredPrivileges(
    _In_ HKEY hServiceKey,
    _Outptr_result_maybenull_ PWSTR *ppszPrivileges,
    _Out_opt_ PDWORD pcbPrivileges)
{
    PWSTR pszPrivileges = NULL;
    PWSTR pszName;
    DWORD dwSize = 0;
    DWORD dwError;
    LUID Luid;

    *ppszPrivileges = NULL;
    if (pcbPrivileges != NULL)
        *pcbPrivileges = 0;

    dwError = RegQueryValueExW(hServiceKey, L"RequiredPrivileges", NULL, NULL, NULL, &dwSize);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;

    if (dwError != ERROR_SUCCESS)
        return dwError;

    pszPrivileges = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwSize + sizeof(WCHAR));
    if (pszPrivileges == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    dwError = RegQueryValueExW(hServiceKey, L"RequiredPrivileges", NULL, NULL, (LPBYTE)pszPrivileges, &dwSize);
    if (dwError != ERROR_SUCCESS)
        goto done;

    if (!ScmIsValidMultiSz(pszPrivileges, dwSize))
    {
        dwError = ERROR_INVALID_PARAMETER;
        goto done;
    }

    for (pszName = pszPrivileges; *pszName != UNICODE_NULL; pszName += wcslen(pszName) + 1)
    {
        if (!LookupPrivilegeValueW(NULL, pszName, &Luid))
        {
            DPRINT1("Unknown required privilege %S\n", pszName);
            dwError = ERROR_NO_SUCH_PRIVILEGE;
            goto done;
        }
    }

    *ppszPrivileges = pszPrivileges;
    if (pcbPrivileges != NULL)
        *pcbPrivileges = dwSize;
    pszPrivileges = NULL;

done:
    if (pszPrivileges != NULL)
        HeapFree(GetProcessHeap(), 0, pszPrivileges);

    return dwError;
}


/**
 * @brief
 * Stores RequiredPrivileges for a Win32 service. An empty list removes the
 * value and a NULL list changes nothing.
 */
DWORD
ScmWriteRequiredPrivileges(
    _In_ HKEY hServiceKey,
    _Inout_ PSERVICE pService,
    _In_reads_bytes_opt_(cbPrivileges) PCWSTR pszPrivileges,
    _In_ DWORD cbPrivileges)
{
    PCWSTR pszName;
    DWORD dwError;
    LUID Luid;

    if (pszPrivileges == NULL)
        return ERROR_SUCCESS;

    if (cbPrivileges < sizeof(WCHAR))
        return ERROR_INVALID_PARAMETER;

    if (*pszPrivileges == UNICODE_NULL)
    {
        dwError = RegDeleteValueW(hServiceKey, L"RequiredPrivileges");
        if (dwError != ERROR_SUCCESS && dwError != ERROR_FILE_NOT_FOUND)
            return dwError;

        pService->bRequiredPrivileges = FALSE;
        return ERROR_SUCCESS;
    }

    if (!ScmIsValidMultiSz(pszPrivileges, cbPrivileges))
        return ERROR_INVALID_PARAMETER;

    for (pszName = pszPrivileges; *pszName != UNICODE_NULL; pszName += wcslen(pszName) + 1)
    {
        if (!LookupPrivilegeValueW(NULL, pszName, &Luid))
            return ERROR_NO_SUCH_PRIVILEGE;
    }

    if (!(pService->Status.dwServiceType & SERVICE_WIN32))
        return ERROR_INVALID_PARAMETER;

    dwError = RegSetValueExW(hServiceKey,
                             L"RequiredPrivileges",
                             0,
                             REG_MULTI_SZ,
                             (const BYTE *)pszPrivileges,
                             cbPrivileges);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    pService->bRequiredPrivileges = TRUE;
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Fills a SERVICE_REQUIRED_PRIVILEGES_INFO buffer with the list stored after
 * the structure and its pointer made relative. The needed size counts the list
 * in wide characters for both string forms.
 */
DWORD
ScmQueryRequiredPrivilegesInfo(
    _In_ HKEY hServiceKey,
    _In_ BOOL bAnsi,
    _Out_writes_bytes_opt_(cbBufSize) LPBYTE lpBuffer,
    _In_ DWORD cbBufSize,
    _Out_ LPDWORD pcbBytesNeeded)
{
    LPSERVICE_REQUIRED_PRIVILEGES_INFOW pInfo = (LPSERVICE_REQUIRED_PRIVILEGES_INFOW)lpBuffer;
    PWSTR pszPrivileges = NULL;
    PCWSTR pszName;
    LPSTR pszOut;
    DWORD cbPrivileges = 0;
    DWORD cbHeader;
    DWORD dwError;
    int cbName;

    /* Both forms hold a single pointer */
    C_ASSERT(sizeof(SERVICE_REQUIRED_PRIVILEGES_INFOA) == sizeof(SERVICE_REQUIRED_PRIVILEGES_INFOW));
    cbHeader = sizeof(*pInfo);

    dwError = ScmQueryRequiredPrivileges(hServiceKey, &pszPrivileges, &cbPrivileges);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    *pcbBytesNeeded = cbHeader + cbPrivileges;
    if (lpBuffer == NULL || cbBufSize < *pcbBytesNeeded)
    {
        dwError = ERROR_INSUFFICIENT_BUFFER;
        goto done;
    }

    if (pszPrivileges == NULL)
    {
        pInfo->pmszRequiredPrivileges = NULL;
        goto done;
    }

    pInfo->pmszRequiredPrivileges = (LPWSTR)(ULONG_PTR)cbHeader;

    if (!bAnsi)
    {
        CopyMemory(lpBuffer + cbHeader, pszPrivileges, cbPrivileges);
        goto done;
    }

    pszOut = (LPSTR)(lpBuffer + cbHeader);
    for (pszName = pszPrivileges; *pszName != UNICODE_NULL; pszName += wcslen(pszName) + 1)
    {
        cbName = WideCharToMultiByte(CP_ACP,
                                     0,
                                     pszName,
                                     -1,
                                     pszOut,
                                     (int)(cbBufSize - (DWORD)((LPBYTE)pszOut - lpBuffer)),
                                     NULL,
                                     NULL);
        if (cbName == 0)
        {
            dwError = GetLastError();
            goto done;
        }

        pszOut += cbName;
    }

    *pszOut = ANSI_NULL;

done:
    if (pszPrivileges != NULL)
        HeapFree(GetProcessHeap(), 0, pszPrivileges);

    return dwError;
}


static
DWORD
ScmReadRequiredPrivileges(
    _In_ PSERVICE pService,
    _Outptr_result_maybenull_ PWSTR *ppszPrivileges)
{
    HKEY hServiceKey;
    DWORD dwError;

    *ppszPrivileges = NULL;

    dwError = ScmOpenServiceKey(pService->lpServiceName, KEY_READ, &hServiceKey);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = ScmQueryRequiredPrivileges(hServiceKey, ppszPrivileges, NULL);

    RegCloseKey(hServiceKey);
    return dwError;
}


static
BOOL
ScmIsPrivilegeInList(
    _In_ PCWSTR pszPrivileges,
    _In_ PLUID pLuid)
{
    PCWSTR pszName;
    LUID Luid;

    for (pszName = pszPrivileges; *pszName != UNICODE_NULL; pszName += wcslen(pszName) + 1)
    {
        if (LookupPrivilegeValueW(NULL, pszName, &Luid) &&
            Luid.LowPart == pLuid->LowPart &&
            Luid.HighPart == pLuid->HighPart)
        {
            return TRUE;
        }
    }

    return FALSE;
}


/**
 * @brief
 * Fails with ERROR_INCOMPATIBLE_SERVICE_PRIVILEGE unless the token holds every
 * privilege of the list.
 */
static
DWORD
ScmCheckPrivilegeList(
    _In_ PTOKEN_PRIVILEGES pTokenPrivileges,
    _In_ PCWSTR pszPrivileges)
{
    PCWSTR pszName;
    DWORD i;
    LUID Luid;

    if (*pszPrivileges == UNICODE_NULL)
        return ERROR_INVALID_DATA;

    for (pszName = pszPrivileges; *pszName != UNICODE_NULL; pszName += wcslen(pszName) + 1)
    {
        if (!LookupPrivilegeValueW(NULL, pszName, &Luid))
            return ERROR_NO_SUCH_PRIVILEGE;

        for (i = 0; i < pTokenPrivileges->PrivilegeCount; i++)
        {
            if (pTokenPrivileges->Privileges[i].Luid.LowPart == Luid.LowPart &&
                pTokenPrivileges->Privileges[i].Luid.HighPart == Luid.HighPart)
            {
                break;
            }
        }

        if (i == pTokenPrivileges->PrivilegeCount)
        {
            DPRINT1("Required privilege %S is missing\n", pszName);
            return ERROR_INCOMPATIBLE_SERVICE_PRIVILEGE;
        }
    }

    return ERROR_SUCCESS;
}


/**
 * @brief
 * Checks that the token of a service process holds the required privileges of pService.
 */
static
DWORD
ScmCheckServicePrivileges(
    _In_ PSERVICE pService,
    _In_opt_ HANDLE hToken,
    _In_opt_ HANDLE hProcess)
{
    PTOKEN_PRIVILEGES pTokenPrivileges = NULL;
    PWSTR pszPrivileges = NULL;
    HANDLE hProcessToken = NULL;
    DWORD dwError;

    if (!pService->bRequiredPrivileges)
        return ERROR_SUCCESS;

    dwError = ScmReadRequiredPrivileges(pService, &pszPrivileges);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (pszPrivileges == NULL)
        return ERROR_INVALID_DATA;

    /* The security process has no handle to look at */
    if (hToken == NULL && hProcess == NULL)
        goto done;

    if (hToken == NULL)
    {
        if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hProcessToken))
        {
            dwError = GetLastError();
            goto done;
        }

        hToken = hProcessToken;
    }

    dwError = ScmGetTokenInformation(hToken, TokenPrivileges, (PVOID *)&pTokenPrivileges);
    if (dwError != ERROR_SUCCESS)
        goto done;

    dwError = ScmCheckPrivilegeList(pTokenPrivileges, pszPrivileges);

done:
    if (pTokenPrivileges != NULL)
        HeapFree(GetProcessHeap(), 0, pTokenPrivileges);

    if (hProcessToken != NULL)
        CloseHandle(hProcessToken);

    HeapFree(GetProcessHeap(), 0, pszPrivileges);
    return dwError;
}


/**
 * @brief
 * Removes from a service process token every privilege that none of its
 * services asks for in RequiredPrivileges. Nothing is removed while one of the
 * hosted services leaves the value out, since that service may use any privilege.
 */
DWORD
ScmRemoveServicePrivileges(
    _In_ PSERVICE pService,
    _In_ PCWSTR pszImagePath,
    _In_opt_ PCWSTR pszAccountName,
    _In_opt_ HANDLE hProcess,
    _In_opt_ HANDLE hToken)
{
    PTOKEN_PRIVILEGES pTokenPrivileges = NULL;
    PTOKEN_PRIVILEGES pRemove = NULL;
    PLIST_ENTRY ServiceEntry;
    PSERVICE pOther;
    PWSTR *ppLists = NULL;
    PWSTR pszList;
    HANDLE hProcessToken = NULL;
    DWORD dwListCount = 0;
    DWORD dwListCapacity = 0;
    DWORD dwOwnList = 0;
    DWORD dwError = ERROR_SUCCESS;
    DWORD i;
    DWORD j;
    BOOL bKeep;

    if (!pService->bRequiredPrivileges)
        return ERROR_SUCCESS;

    for (ServiceEntry = ServiceListHead.Flink;
         ServiceEntry != &ServiceListHead;
         ServiceEntry = ServiceEntry->Flink)
    {
        pOther = CONTAINING_RECORD(ServiceEntry, SERVICE, ServiceListEntry);

        if (pOther != pService)
        {
            if (!ScmIsShareProcessService(pService) ||
                !ScmIsShareProcessService(pOther) ||
                !ScmIsCohostedService(pService, pszImagePath, pOther))
            {
                continue;
            }

            /* A virtual account belongs to one service and cannot be shared */
            if (ScmIsVirtualAccountName(pszAccountName))
            {
                DPRINT1("%S cannot share the virtual account %S with %S\n",
                        pOther->lpServiceName, pszAccountName, pService->lpServiceName);
                dwError = ERROR_DIFFERENT_SERVICE_ACCOUNT;
                goto done;
            }

            /* A hosted service without the value may need any privilege */
            if (!pOther->bRequiredPrivileges)
            {
                dwError = ScmCheckServicePrivileges(pService, hToken, hProcess);
                goto done;
            }
        }

        dwError = ScmReadRequiredPrivileges(pOther, &pszList);
        if (pszList == NULL)
        {
            if (pOther != pService)
            {
                dwError = ERROR_SUCCESS;
                continue;
            }

            if (dwError == ERROR_SUCCESS)
                dwError = ERROR_INVALID_DATA;
            goto done;
        }

        if (dwListCount == dwListCapacity)
        {
            dwListCapacity = (dwListCapacity == 0) ? 8 : dwListCapacity * 2;
            if (ppLists == NULL)
                ppLists = HeapAlloc(GetProcessHeap(), 0, dwListCapacity * sizeof(PWSTR));
            else
                ppLists = HeapReAlloc(GetProcessHeap(), 0, ppLists, dwListCapacity * sizeof(PWSTR));

            if (ppLists == NULL)
            {
                HeapFree(GetProcessHeap(), 0, pszList);
                dwListCount = 0;
                dwError = ERROR_NOT_ENOUGH_MEMORY;
                goto done;
            }
        }

        if (pOther == pService)
            dwOwnList = dwListCount;

        ppLists[dwListCount++] = pszList;
    }

    if (hToken == NULL)
    {
        if (!OpenProcessToken(hProcess, TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hProcessToken))
        {
            dwError = GetLastError();
            goto done;
        }

        hToken = hProcessToken;
    }

    dwError = ScmGetTokenInformation(hToken, TokenPrivileges, (PVOID *)&pTokenPrivileges);
    if (dwError != ERROR_SUCCESS)
        goto done;

    dwError = ScmCheckPrivilegeList(pTokenPrivileges, ppLists[dwOwnList]);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Token for %S lacks a required privilege (Error %lu)\n",
                pService->lpServiceName, dwError);
        goto done;
    }

    pRemove = HeapAlloc(GetProcessHeap(),
                        HEAP_ZERO_MEMORY,
                        FIELD_OFFSET(TOKEN_PRIVILEGES, Privileges[pTokenPrivileges->PrivilegeCount + 1]));
    if (pRemove == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    for (i = 0; i < pTokenPrivileges->PrivilegeCount; i++)
    {
        /* Change notify stays, every process needs it to traverse directories */
        bKeep = (pTokenPrivileges->Privileges[i].Luid.LowPart == SE_CHANGE_NOTIFY_PRIVILEGE &&
                 pTokenPrivileges->Privileges[i].Luid.HighPart == 0);

        for (j = 0; !bKeep && j < dwListCount; j++)
            bKeep = ScmIsPrivilegeInList(ppLists[j], &pTokenPrivileges->Privileges[i].Luid);

        if (bKeep)
            continue;

        pRemove->Privileges[pRemove->PrivilegeCount].Luid = pTokenPrivileges->Privileges[i].Luid;
        pRemove->Privileges[pRemove->PrivilegeCount].Attributes = SE_PRIVILEGE_REMOVED;
        pRemove->PrivilegeCount++;
    }

    if (pRemove->PrivilegeCount != 0 &&
        !AdjustTokenPrivileges(hToken, FALSE, pRemove, 0, NULL, NULL))
    {
        dwError = GetLastError();
        DPRINT1("Removing privileges for %S failed (Error %lu)\n",
                pService->lpServiceName, dwError);
    }

done:
    if (pRemove != NULL)
        HeapFree(GetProcessHeap(), 0, pRemove);

    if (pTokenPrivileges != NULL)
        HeapFree(GetProcessHeap(), 0, pTokenPrivileges);

    if (hProcessToken != NULL)
        CloseHandle(hProcessToken);

    for (i = 0; i < dwListCount; i++)
        HeapFree(GetProcessHeap(), 0, ppLists[i]);

    if (ppLists != NULL)
        HeapFree(GetProcessHeap(), 0, ppLists);

    return dwError;
}


static
BOOL
ScmIsServiceSidInToken(
    _In_ PSERVICE pService,
    _In_opt_ HANDLE hToken)
{
    PSID pServiceSid = NULL;
    BOOL bFound;

    if (pService->dwServiceSidType == SERVICE_SID_TYPE_NONE)
        return TRUE;

    if (hToken == NULL)
        return FALSE;

    if (ScmCreateServiceSid(ScmGetServiceSidName(pService), &pServiceSid) != ERROR_SUCCESS)
        return FALSE;

    bFound = ScmIsSidInToken(hToken, pServiceSid);

    LocalFree(pServiceSid);
    return bFound;
}


/**
 * @brief
 * Checks that a service can join a running process: the restricted state has
 * to agree, its SID has to be in the token, the token has to hold its
 * required privileges and its account has to log on.
 */
DWORD
ScmCheckJoinServiceImage(
    _In_ PSERVICE pService,
    _In_ PSERVICE_IMAGE pImage)
{
    BOOL bRestricted = (pService->dwServiceSidType == SERVICE_SID_TYPE_RESTRICTED);
    DWORD dwError;

    if (!pImage->bSkipSidChecks)
    {
        if (bRestricted != pImage->bRestrictedToken)
        {
            DPRINT1("Restricted state of %S does not match its process\n", pService->lpServiceName);
            return ERROR_INCOMPATIBLE_SERVICE_SID_TYPE;
        }

        if (!ScmIsServiceSidInToken(pService, pImage->hToken))
        {
            DPRINT1("Process token lacks the SID of %S\n", pService->lpServiceName);
            return ERROR_INCOMPATIBLE_SERVICE_SID_TYPE;
        }
    }

    dwError = ScmCheckServicePrivileges(pService,
                                        pImage->hToken,
                                        (pImage->hProcess != INVALID_HANDLE_VALUE) ? pImage->hProcess : NULL);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Other accounts are logged on again to prove the credentials of this service */
    if (pImage->bSkipSidChecks ||
        pImage->pszAccountName == NULL ||
        _wcsicmp(pImage->pszAccountName, L"LocalSystem") == 0)
    {
        return ERROR_SUCCESS;
    }

    return ScmValidateServiceLogon(pService, pImage->pszAccountName);
}


/**
 * @brief
 * Lets the logon SID open the token of a write restricted service process,
 * which its own SIDs could not write to otherwise.
 */
DWORD
ScmAdjustTokenObjectSecurity(
    _In_ HANDLE hProcess,
    _In_ PSID pLogonSid)
{
    SECURITY_DESCRIPTOR NewDescriptor;
    PSECURITY_DESCRIPTOR pDescriptor = NULL;
    ACL_SIZE_INFORMATION SizeInfo;
    HANDLE hToken = NULL;
    PACL pNewDacl = NULL;
    PACL pDacl = NULL;
    PVOID pAce;
    BOOL bPresent = FALSE;
    BOOL bDefaulted = FALSE;
    DWORD dwLength = 0;
    DWORD dwAclSize;
    DWORD dwError = ERROR_SUCCESS;
    DWORD i;

    if (!OpenProcessToken(hProcess, WRITE_DAC | READ_CONTROL, &hToken))
        return GetLastError();

    if (GetKernelObjectSecurity(hToken, DACL_SECURITY_INFORMATION, NULL, 0, &dwLength) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        dwError = ERROR_INVALID_DATA;
        goto done;
    }

    pDescriptor = HeapAlloc(GetProcessHeap(), 0, dwLength);
    if (pDescriptor == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    if (!GetKernelObjectSecurity(hToken, DACL_SECURITY_INFORMATION, pDescriptor, dwLength, &dwLength) ||
        !GetSecurityDescriptorDacl(pDescriptor, &bPresent, &pDacl, &bDefaulted))
    {
        dwError = GetLastError();
        goto done;
    }

    ZeroMemory(&SizeInfo, sizeof(SizeInfo));
    if (bPresent && pDacl != NULL &&
        !GetAclInformation(pDacl, &SizeInfo, sizeof(SizeInfo), AclSizeInformation))
    {
        dwError = GetLastError();
        goto done;
    }

    dwAclSize = sizeof(ACL) + SizeInfo.AclBytesInUse +
                FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + GetLengthSid(pLogonSid);

    pNewDacl = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwAclSize);
    if (pNewDacl == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    if (!InitializeAcl(pNewDacl, dwAclSize, ACL_REVISION))
    {
        dwError = GetLastError();
        goto done;
    }

    /* Keep the present entries and append the logon SID */
    for (i = 0; i < SizeInfo.AceCount; i++)
    {
        if (!GetAce(pDacl, i, &pAce) ||
            !AddAce(pNewDacl, ACL_REVISION, MAXDWORD, pAce, ((PACE_HEADER)pAce)->AceSize))
        {
            dwError = GetLastError();
            goto done;
        }
    }

    if (!AddAccessAllowedAce(pNewDacl, ACL_REVISION, GENERIC_ALL, pLogonSid) ||
        !InitializeSecurityDescriptor(&NewDescriptor, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&NewDescriptor, TRUE, pNewDacl, FALSE) ||
        !SetKernelObjectSecurity(hToken, DACL_SECURITY_INFORMATION, &NewDescriptor))
    {
        dwError = GetLastError();
    }

done:
    if (pNewDacl != NULL)
        HeapFree(GetProcessHeap(), 0, pNewDacl);

    if (pDescriptor != NULL)
        HeapFree(GetProcessHeap(), 0, pDescriptor);

    CloseHandle(hToken);
    return dwError;
}


static
VOID
ScmSetMapping(
    _Out_ PLSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT pMapping,
    _In_ PCWSTR pszDomainName,
    _In_opt_ PCWSTR pszAccountName,
    _In_ PSID pSid)
{
    RtlInitUnicodeString(&pMapping->DomainName, pszDomainName);
    RtlInitUnicodeString(&pMapping->AccountName, pszAccountName);
    pMapping->Sid = pSid;
    pMapping->Flags = 0;
}


/**
 * @brief
 * Tells LSA the names of the service SIDs, so NT SERVICE\<name> resolves for
 * every Win32 service along with ALL SERVICES and ALL RESTRICTED SERVICES.
 */
VOID
ScmRegisterServiceSidNames(VOID)
{
    LSA_SID_NAME_MAPPING_OPERATION_ADD_MULTIPLE_INPUT Input;
    PLSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT pMappings = NULL;
    ULONG ServiceBaseSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG RestrictedBaseSidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    PSID pAllServicesSid = NULL;
    PSID pAllRestrictedSid = NULL;
    PLIST_ENTRY ServiceEntry;
    PSERVICE pService;
    PVOID pOutput = NULL;
    DWORD dwServiceCount = 0;
    DWORD dwCount = 0;
    DWORD i;
    NTSTATUS Status;

    ScmLockDatabaseShared();

    for (ServiceEntry = ServiceListHead.Flink;
         ServiceEntry != &ServiceListHead;
         ServiceEntry = ServiceEntry->Flink)
    {
        pService = CONTAINING_RECORD(ServiceEntry, SERVICE, ServiceListEntry);
        if (pService->Status.dwServiceType & SERVICE_WIN32)
            dwServiceCount++;
    }

    pMappings = HeapAlloc(GetProcessHeap(),
                          HEAP_ZERO_MEMORY,
                          (dwServiceCount + 4) * sizeof(*pMappings));
    if (pMappings == NULL)
        goto done;

    if (!AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_SERVICE_ID_BASE_RID, 0,
                                  0, 0, 0, 0, 0, 0, &pAllServicesSid) ||
        !AllocateAndInitializeSid(&NtAuthority, 2, SCM_RESTRICTED_SERVICES_RID, 0,
                                  0, 0, 0, 0, 0, 0, &pAllRestrictedSid))
    {
        goto done;
    }

    ScmSetMapping(&pMappings[dwCount++], NtServiceDomain, NULL,
                  ScmInitSid(ServiceBaseSidBuffer, 5, SECURITY_SERVICE_ID_BASE_RID));
    ScmSetMapping(&pMappings[dwCount++], RestrictedServicesDomain, NULL,
                  ScmInitSid(RestrictedBaseSidBuffer, 5, SCM_RESTRICTED_SERVICES_RID));
    ScmSetMapping(&pMappings[dwCount++], NtServiceDomain, L"ALL SERVICES", pAllServicesSid);
    ScmSetMapping(&pMappings[dwCount++], RestrictedServicesDomain, L"ALL RESTRICTED SERVICES", pAllRestrictedSid);

    for (ServiceEntry = ServiceListHead.Flink;
         ServiceEntry != &ServiceListHead && dwCount < dwServiceCount + 4;
         ServiceEntry = ServiceEntry->Flink)
    {
        pService = CONTAINING_RECORD(ServiceEntry, SERVICE, ServiceListEntry);
        if (!(pService->Status.dwServiceType & SERVICE_WIN32))
            continue;

        if (ScmCreateServiceSid(ScmGetServiceSidName(pService), &pMappings[dwCount].Sid) != ERROR_SUCCESS)
        {
            DPRINT1("No service SID for %S\n", pService->lpServiceName);
            goto done;
        }

        RtlInitUnicodeString(&pMappings[dwCount].DomainName, NtServiceDomain);
        RtlInitUnicodeString(&pMappings[dwCount].AccountName, ScmGetServiceSidName(pService));
        dwCount++;
    }

    Input.Count = dwCount;
    Input.Mappings = pMappings;

    Status = LsaManageSidNameMapping(LsaSidNameMappingOperation_AddMultiple, &Input, &pOutput);
    if (!NT_SUCCESS(Status))
        DPRINT1("Registering %lu service SID names failed (Status 0x%08lx)\n", dwCount, Status);

done:
    ScmUnlockDatabase();

    if (pOutput != NULL)
        LsaFreeMemory(pOutput);

    if (pMappings != NULL)
    {
        for (i = 4; i < dwCount; i++)
            LocalFree(pMappings[i].Sid);

        HeapFree(GetProcessHeap(), 0, pMappings);
    }

    if (pAllRestrictedSid != NULL)
        FreeSid(pAllRestrictedSid);

    if (pAllServicesSid != NULL)
        FreeSid(pAllServicesSid);
}


/**
 * @brief
 * Adds or removes the NT SERVICE name of a created or deleted service.
 */
VOID
ScmUpdateServiceSidName(
    _In_ PCWSTR pszServiceName,
    _In_ BOOL bAdd)
{
    LSA_SID_NAME_MAPPING_OPERATION_ADD_INPUT AddInput;
    LSA_SID_NAME_MAPPING_OPERATION_REMOVE_INPUT RemoveInput;
    PVOID pOutput = NULL;
    PSID pSid = NULL;
    NTSTATUS Status;

    if (bAdd)
    {
        if (ScmCreateServiceSid(pszServiceName, &pSid) != ERROR_SUCCESS)
            return;

        ScmSetMapping(&AddInput, NtServiceDomain, pszServiceName, pSid);
        Status = LsaManageSidNameMapping(LsaSidNameMappingOperation_Add, &AddInput, &pOutput);
    }
    else
    {
        RtlInitUnicodeString(&RemoveInput.DomainName, NtServiceDomain);
        RtlInitUnicodeString(&RemoveInput.AccountName, pszServiceName);
        Status = LsaManageSidNameMapping(LsaSidNameMappingOperation_Remove, &RemoveInput, &pOutput);
    }

    if (!NT_SUCCESS(Status))
        DPRINT("SID name of %S not updated (Status 0x%08lx)\n", pszServiceName, Status);

    if (pOutput != NULL)
        LsaFreeMemory(pOutput);

    if (pSid != NULL)
        LocalFree(pSid);
}

/* EOF */
