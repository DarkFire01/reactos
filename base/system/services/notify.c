/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service status change notifications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "services.h"

#include <ndk/exfuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/psfuncs.h>
#include <strsafe.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

#define SCM_NOTIFY_BLOCK_TAG        0x6B426E53  /* 'SnBk' */
#define SCM_NOTIFY_QUEUE_TAG        0x75516E53  /* 'SnQu' */

/* Notification events past the seven service states */
#define SCM_EVENT_CREATED           8
#define SCM_EVENT_DELETED           9
#define SCM_EVENT_DELETE_PENDING    10

#define SCM_NOTIFY_CREATE_DELETE    (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)
#define SCM_NOTIFY_SERVICE_EVENTS   (0x7F | SERVICE_NOTIFY_DELETE_PENDING)
#define SCM_NOTIFY_ALL_EVENTS       (SCM_NOTIFY_CREATE_DELETE | SCM_NOTIFY_SERVICE_EVENTS)

/* A handle that never saw an event */
#define SCM_NO_SEQUENCE             0xFFFFFFFF
#define SCM_SEQUENCE_WRAP           0xFFFFFFFE

/* Handle notify state flags */
#define SCM_HANDLE_LOCAL            0x1
#define SCM_HANDLE_QUEUED           0x2
#define SCM_HANDLE_CREATE_DELETE    0x4

/* Block flags */
#define SCM_BLOCK_APC_QUEUED        0x1
#define SCM_BLOCK_IN_QUEUE          0x2
#define SCM_BLOCK_PENDING           0x4

/* Rights on a WNF state name */
#define SCM_WNF_SUBSCRIBE           0x0001
#define SCM_WNF_PUBLISH             0x0002

/* Levels of RI_ScQueryServiceConfig that return a state name */
#define SCM_STATE_NAME_DATABASE     2
#define SCM_STATE_NAME_STATUS       3
#define SCM_STATE_NAME_PROPERTY     4

typedef struct _SCM_NOTIFY_QUEUE
{
    DWORD Tag;
    GUID ClientGuid;
    LIST_ENTRY QueueEntry;
    LIST_ENTRY CompletedList;
    ULONG CompletedCount;
    ULONG HandleCount;
    ULONG Waiters;
    BOOL bContextClosed;
    HANDLE hEvent;
} SCM_NOTIFY_QUEUE, *PSCM_NOTIFY_QUEUE;

typedef struct _SCM_NOTIFY_BLOCK
{
    DWORD Tag;
    DWORD dwInfoLevel;
    DWORD dwFlags;
    DWORD dwClientPid;
    ULONGLONG ClientCreateTime;
    SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    LIST_ENTRY Entry;
    PSERVICE pService;
    PSCM_NOTIFY_QUEUE Queue;
    struct _SCM_HANDLE_NOTIFY *Owner;
} SCM_NOTIFY_BLOCK, *PSCM_NOTIFY_BLOCK;

struct _SCM_HANDLE_NOTIFY
{
    PSCM_NOTIFY_BLOCK Block;
    PSCM_NOTIFY_QUEUE Queue;
    DWORD dwLastSequence;
    DWORD dwFlags;
};

typedef struct _SCM_NOTIFY_CONTEXT
{
    DWORD Tag;
    PVOID Object;
} SCM_NOTIFY_CONTEXT, *PSCM_NOTIFY_CONTEXT;

typedef struct _SCM_CREATE_DELETE_ENTRY
{
    LIST_ENTRY Entry;
    DWORD dwSequence;
    DWORD dwEvent;
    WCHAR szServiceName[1];
} SCM_CREATE_DELETE_ENTRY, *PSCM_CREATE_DELETE_ENTRY;

static CRITICAL_SECTION ScmNotifyLock;
static BOOL ScmNotifyReady = FALSE;
static LIST_ENTRY ScmNotifyPendingList;
static LIST_ENTRY ScmNotifyQueueList;
static ULONG ScmNotifyQueueCount = 0;
static ULONG ScmNotifyCount = 0;
static GUID ScmProcessGuid;

/* Created and deleted service history for manager handles */
static DWORD ScmCreateDeleteSequence = 0;
static ULONG ScmCreateDeleteHandles = 0;
static ULONG ScmCreateDeleteRequests = 0;
static LIST_ENTRY ScmCreateDeleteCache;
static ULONG ScmCreateDeleteCacheCount = 0;
static DWORD ScmCacheOldest = 0;
static DWORD ScmCacheNewest = 0;

/* Workstation defaults, raised on servers */
static ULONG ScmMaxNotifyRequests = 3000;
static ULONG ScmMaxRemoteQueues = 128;
static ULONG ScmMaxCreateDeleteCache = 300;

/* Published when a service is created, deleted or marked for delete */
static WNF_STATE_NAME ScmDatabaseStateName;

/* FUNCTIONS *****************************************************************/

/**
 * @brief
 * Sets up the notification lock and lists. Called once before the RPC server starts.
 */
VOID
ScmInitNotifications(VOID)
{
    InitializeCriticalSection(&ScmNotifyLock);
    InitializeListHead(&ScmNotifyPendingList);
    InitializeListHead(&ScmNotifyQueueList);
    InitializeListHead(&ScmCreateDeleteCache);
}


static
DWORD
ScmNotifyEventMask(
    _In_ DWORD dwEvent)
{
    if (dwEvent == 0 || dwEvent > SCM_EVENT_DELETE_PENDING)
        return 0;

    return 1UL << (dwEvent - 1);
}


static
DWORD
ScmNextSequence(
    _In_ DWORD dwSequence)
{
    return (dwSequence + 1) % SCM_SEQUENCE_WRAP;
}


static
BOOL
ScmIsStateNameSet(
    _In_ const WNF_STATE_NAME *StateName)
{
    return StateName->Data[0] != 0 || StateName->Data[1] != 0;
}


/**
 * @brief
 * Publishes an event to the WNF names a local client may watch. The caller holds the notify lock.
 *
 * A service name gets the event mask. The database name gets no data. A deleted service
 * publishes nothing on its own name, which goes away with the record.
 */
static
VOID
ScmPublishStateEvent(
    _In_ PSERVICE pService,
    _In_ DWORD dwEvent)
{
    DWORD dwMask = ScmNotifyEventMask(dwEvent);

    if (dwEvent >= SCM_EVENT_CREATED &&
        dwEvent <= SCM_EVENT_DELETE_PENDING &&
        ScmIsStateNameSet(&ScmDatabaseStateName))
    {
        RtlPublishWnfStateData(ScmDatabaseStateName, NULL, NULL, 0, NULL);
    }

    if (dwEvent != SCM_EVENT_DELETED && ScmIsStateNameSet(&pService->StatusStateName))
        RtlPublishWnfStateData(pService->StatusStateName, NULL, &dwMask, sizeof(dwMask), NULL);
}


/**
 * @brief
 * Builds the security of a state name from the security of its object.
 *
 * SYSTEM may publish and delete. Every allow or deny entry of the object that covers
 * the given access becomes the same entry for subscribe.
 */
static
DWORD
ScmCreateStateNameSd(
    _In_ PSECURITY_DESCRIPTOR pObjectSd,
    _In_ PGENERIC_MAPPING Mapping,
    _In_ ACCESS_MASK Access,
    _Out_ PSECURITY_DESCRIPTOR *ppStateSd)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    SECURITY_DESCRIPTOR Absolute;
    PSECURITY_DESCRIPTOR pRelative;
    PACCESS_ALLOWED_ACE Ace;
    BOOLEAN bPresent = FALSE;
    BOOLEAN bDefaulted = FALSE;
    ACCESS_MASK AceAccess;
    PACL pObjectDacl = NULL;
    PACL pDacl;
    PSID pSid;
    SID SystemSid;
    ULONG AclSize;
    ULONG Length = 0;
    ULONG i;

    *ppStateSd = NULL;

    RtlInitializeSid(&SystemSid, &NtAuthority, 1);
    *RtlSubAuthoritySid(&SystemSid, 0) = SECURITY_LOCAL_SYSTEM_RID;

    RtlCreateSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION);

    if (NT_SUCCESS(RtlGetOwnerSecurityDescriptor(pObjectSd, &pSid, &bDefaulted)))
        RtlSetOwnerSecurityDescriptor(&Absolute, pSid, bDefaulted);
    if (NT_SUCCESS(RtlGetGroupSecurityDescriptor(pObjectSd, &pSid, &bDefaulted)))
        RtlSetGroupSecurityDescriptor(&Absolute, pSid, bDefaulted);
    if (!NT_SUCCESS(RtlGetDaclSecurityDescriptor(pObjectSd, &bPresent, &pObjectDacl, &bDefaulted)) || !bPresent)
        pObjectDacl = NULL;

    AclSize = (pObjectDacl ? pObjectDacl->AclSize : sizeof(ACL)) +
              sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(&SystemSid);

    pDacl = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, AclSize);
    if (pDacl == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    RtlCreateAcl(pDacl, AclSize, ACL_REVISION);
    RtlAddAccessAllowedAce(pDacl, ACL_REVISION, SCM_WNF_PUBLISH | DELETE, &SystemSid);

    for (i = 0; pObjectDacl != NULL && NT_SUCCESS(RtlGetAce(pObjectDacl, i, (PVOID *)&Ace)); i++)
    {
        AceAccess = Ace->Mask;
        RtlMapGenericMask(&AceAccess, Mapping);
        if (!(AceAccess & Access))
            continue;

        if (Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE)
            RtlAddAccessAllowedAce(pDacl, ACL_REVISION, SCM_WNF_SUBSCRIBE, (PSID)&Ace->SidStart);
        else if (Ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
            RtlAddAccessDeniedAce(pDacl, ACL_REVISION, SCM_WNF_SUBSCRIBE, (PSID)&Ace->SidStart);
    }

    RtlSetDaclSecurityDescriptor(&Absolute, TRUE, pDacl, FALSE);

    RtlAbsoluteToSelfRelativeSD(&Absolute, NULL, &Length);
    pRelative = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (pRelative != NULL && !NT_SUCCESS(RtlAbsoluteToSelfRelativeSD(&Absolute, pRelative, &Length)))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, pRelative);
        pRelative = NULL;
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, pDacl);

    if (pRelative == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    *ppStateSd = pRelative;
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Creates a temporary state name that holds an event mask at most.
 */
static
DWORD
ScmCreateStateName(
    _In_ PSECURITY_DESCRIPTOR pObjectSd,
    _In_ PGENERIC_MAPPING Mapping,
    _In_ ACCESS_MASK Access,
    _Out_ PWNF_STATE_NAME StateName)
{
    PSECURITY_DESCRIPTOR pStateSd;
    NTSTATUS Status;
    DWORD dwError;

    dwError = ScmCreateStateNameSd(pObjectSd, Mapping, Access, &pStateSd);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    Status = NtCreateWnfStateName(StateName,
                                  WnfTemporaryStateName,
                                  WnfDataScopeSystem,
                                  FALSE,
                                  NULL,
                                  sizeof(DWORD),
                                  pStateSd);

    RtlFreeHeap(RtlGetProcessHeap(), 0, pStateSd);

    if (!NT_SUCCESS(Status))
    {
        RtlZeroMemory(StateName, sizeof(*StateName));
        return RtlNtStatusToDosError(Status);
    }

    return ERROR_SUCCESS;
}


/**
 * @brief
 * Returns a state name for RI_ScQueryServiceConfig, creating it on first use.
 *
 * @param[in] dwInfoLevel
 * 2 for the database, 3 for the status of a service, 4 for its properties.
 * The caller holds the database lock.
 */
DWORD
ScmGetStateName(
    _In_opt_ PSERVICE pService,
    _In_ DWORD dwInfoLevel,
    _Out_ PULONGLONG pStateName)
{
    PSECURITY_DESCRIPTOR pObjectSd;
    PGENERIC_MAPPING Mapping;
    PWNF_STATE_NAME StateName;
    ACCESS_MASK Access;
    DWORD dwMask;
    DWORD dwError = ERROR_SUCCESS;

    if (dwInfoLevel == SCM_STATE_NAME_DATABASE)
    {
        StateName = &ScmDatabaseStateName;
        Access = SC_MANAGER_ENUMERATE_SERVICE;
    }
    else if (pService == NULL)
    {
        return ERROR_INVALID_HANDLE;
    }
    else if (dwInfoLevel == SCM_STATE_NAME_STATUS)
    {
        StateName = &pService->StatusStateName;
        Access = SERVICE_QUERY_STATUS;
    }
    else
    {
        StateName = &pService->PropertyStateName;
        Access = SERVICE_QUERY_CONFIG;
    }

    EnterCriticalSection(&ScmNotifyLock);

    if (ScmIsStateNameSet(StateName))
        goto done;

    /* A service without security falls back to the manager security */
    if (dwInfoLevel != SCM_STATE_NAME_DATABASE && pService->pSecurityDescriptor != NULL)
    {
        pObjectSd = pService->pSecurityDescriptor;
        Mapping = &ScmServiceMapping;
    }
    else
    {
        pObjectSd = pManagerSD;
        Mapping = &ScmManagerMapping;
    }

    if (pObjectSd == NULL)
    {
        dwError = ERROR_INVALID_SECURITY_DESCR;
        goto done;
    }

    dwError = ScmCreateStateName(pObjectSd, Mapping, Access, StateName);
    if (dwError != ERROR_SUCCESS)
        goto done;

    /* A new status name starts with the current state, the others with no data */
    if (dwInfoLevel == SCM_STATE_NAME_STATUS)
    {
        dwMask = ScmNotifyEventMask(pService->Status.dwCurrentState);
        RtlPublishWnfStateData(*StateName, NULL, &dwMask, sizeof(dwMask), NULL);
    }
    else
    {
        RtlPublishWnfStateData(*StateName, NULL, NULL, 0, NULL);
    }

done:
    if (dwError == ERROR_SUCCESS)
        RtlCopyMemory(pStateName, StateName, sizeof(*pStateName));

    LeaveCriticalSection(&ScmNotifyLock);

    return dwError;
}


/**
 * @brief
 * Tells local clients the configuration of a service changed.
 */
VOID
ScmNotifyPropertyChange(
    _In_ PSERVICE pService)
{
    EnterCriticalSection(&ScmNotifyLock);

    if (ScmIsStateNameSet(&pService->PropertyStateName))
        RtlPublishWnfStateData(pService->PropertyStateName, NULL, NULL, 0, NULL);

    LeaveCriticalSection(&ScmNotifyLock);
}


/**
 * @brief
 * Deletes the state names of a service record that goes away.
 */
VOID
ScmDeleteStateNames(
    _In_ PSERVICE pService)
{
    EnterCriticalSection(&ScmNotifyLock);

    if (ScmIsStateNameSet(&pService->StatusStateName))
        NtDeleteWnfStateName(&pService->StatusStateName);
    if (ScmIsStateNameSet(&pService->PropertyStateName))
        NtDeleteWnfStateName(&pService->PropertyStateName);

    RtlZeroMemory(&pService->StatusStateName, sizeof(pService->StatusStateName));
    RtlZeroMemory(&pService->PropertyStateName, sizeof(pService->PropertyStateName));

    LeaveCriticalSection(&ScmNotifyLock);
}


/**
 * @brief
 * Reads the notification limits the first time a client registers.
 */
static
VOID
ScmReadNotifySettings(VOID)
{
    NT_PRODUCT_TYPE ProductType = NtProductWinNt;
    HKEY hKey;
    DWORD dwType;
    DWORD dwValue;
    DWORD cbValue;
    ULONG i;
    static const struct
    {
        PCWSTR pszName;
        PULONG pLimit;
        ULONG ServerLimit;
    } Limits[] =
    {
        { L"MaxRemoteNotifyQueues", &ScmMaxRemoteQueues, 1024 },
        { L"MaxNotifyRequests", &ScmMaxNotifyRequests, 30000 },
        { L"MaxCreateDeleteCacheEntries", &ScmMaxCreateDeleteCache, 1500 },
    };

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"System\\CurrentControlSet\\Control",
                      0,
                      KEY_READ,
                      &hKey) != ERROR_SUCCESS)
    {
        return;
    }

    RtlGetNtProductType(&ProductType);

    for (i = 0; i < ARRAYSIZE(Limits); i++)
    {
        cbValue = sizeof(dwValue);
        if (RegQueryValueExW(hKey, Limits[i].pszName, NULL, &dwType, (LPBYTE)&dwValue, &cbValue) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            *Limits[i].pLimit = dwValue;
        }
        else if (ProductType != NtProductWinNt)
        {
            *Limits[i].pLimit = Limits[i].ServerLimit;
        }
    }

    RegCloseKey(hKey);
}


/**
 * @brief
 * Finishes setup on the first registration. Events posted before it are not tracked.
 */
static
DWORD
ScmNotifyStartup(VOID)
{
    RPC_STATUS Status;

    if (ScmNotifyReady)
        return ERROR_SUCCESS;

    Status = UuidCreate(&ScmProcessGuid);
    if (Status != RPC_S_OK)
        return Status;

    ScmReadNotifySettings();
    ScmNotifyReady = TRUE;
    return ERROR_SUCCESS;
}


static
BOOL
ScmIsManagerBlock(
    _In_ PSCM_NOTIFY_BLOCK Block)
{
    return (Block->Params.dwNotifyMask & SCM_NOTIFY_CREATE_DELETE) != 0;
}


static
VOID
ScmFreeBlock(
    _In_ PSCM_NOTIFY_BLOCK Block)
{
    if (Block->Params.pszServiceNames != NULL)
        HeapFree(GetProcessHeap(), 0, Block->Params.pszServiceNames);

    Block->Tag = 0;
    HeapFree(GetProcessHeap(), 0, Block);
}


/**
 * @brief
 * Takes a pending block off the pending list and fixes the request counts.
 */
static
VOID
ScmRemovePendingBlock(
    _Inout_ PSCM_NOTIFY_BLOCK Block)
{
    if (!(Block->dwFlags & SCM_BLOCK_PENDING))
        return;

    RemoveEntryList(&Block->Entry);
    InitializeListHead(&Block->Entry);
    Block->dwFlags &= ~SCM_BLOCK_PENDING;
    ScmNotifyCount--;

    if (ScmIsManagerBlock(Block) &&
        Block->Owner != NULL &&
        (Block->Owner->dwFlags & SCM_HANDLE_CREATE_DELETE))
    {
        ScmCreateDeleteRequests--;
    }
}


/**
 * @brief
 * Opens the client thread a notification will run on, which must belong to the client process.
 */
static
DWORD
ScmOpenClientThread(
    _In_ DWORD dwProcessId,
    _In_ DWORD dwThreadId,
    _Out_opt_ PHANDLE phThread)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    CLIENT_ID ClientId;
    HANDLE hThread = NULL;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    ClientId.UniqueProcess = UlongToHandle(dwProcessId);
    ClientId.UniqueThread = UlongToHandle(dwThreadId);

    Status = NtOpenThread(&hThread, THREAD_SET_CONTEXT, &ObjectAttributes, &ClientId);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    if (phThread != NULL)
        *phThread = hThread;
    else
        NtClose(hThread);

    return ERROR_SUCCESS;
}


/**
 * @brief
 * Runs the client callback for a local client on the thread that registered.
 */
static
DWORD
ScmQueueNotifyApc(
    _In_ PSCM_NOTIFY_BLOCK Block)
{
    FILETIME CreationTime;
    FILETIME Unused;
    ULARGE_INTEGER Created;
    HANDLE hProcess;
    HANDLE hThread = NULL;
    PVOID Routine = NULL;
    PVOID Context = NULL;
    NTSTATUS Status;
    DWORD dwError;

    hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Block->dwClientPid);
    if (hProcess == NULL)
        return GetLastError();

    if (!GetProcessTimes(hProcess, &CreationTime, &Unused, &Unused, &Unused))
    {
        dwError = GetLastError();
        goto done;
    }

    /* The id may belong to a newer process by now */
    Created.LowPart = CreationTime.dwLowDateTime;
    Created.HighPart = CreationTime.dwHighDateTime;
    if (Created.QuadPart != Block->ClientCreateTime)
    {
        dwError = ERROR_PROCESS_ABORTED;
        goto done;
    }

    dwError = ScmOpenClientThread(Block->dwClientPid, (DWORD)Block->Params.ullThreadId, &hThread);
    if (dwError != ERROR_SUCCESS)
        goto done;

    RtlCopyMemory(&Routine, Block->Params.CallbackAddressArray, sizeof(Routine));
    RtlCopyMemory(&Context, Block->Params.CallbackParamAddressArray, sizeof(Context));

    Status = NtQueueApcThread(hThread, (PKNORMAL_ROUTINE)Routine, Context, NULL, NULL);
    dwError = NT_SUCCESS(Status) ? ERROR_SUCCESS : RtlNtStatusToDosError(Status);

    NtClose(hThread);

done:
    CloseHandle(hProcess);
    return dwError;
}


/**
 * @brief
 * Fills in a satisfied block and hands it to its client.
 */
static
VOID
ScmCompleteBlock(
    _Inout_ PSCM_NOTIFY_BLOCK Block,
    _In_opt_ PSERVICE pService,
    _In_ DWORD dwSequence,
    _In_ DWORD dwTriggered,
    _In_ DWORD dwStatus,
    _In_opt_ PWSTR pszNames)
{
    LPSERVICE_STATUS_PROCESS ServiceStatus = &Block->Params.ServiceStatus;
    DWORD dwError;

    ScmRemovePendingBlock(Block);

    if (Block->Owner != NULL)
        Block->Owner->dwLastSequence = dwSequence;

    if (pService != NULL)
    {
        RtlCopyMemory(ServiceStatus, &pService->Status, sizeof(SERVICE_STATUS));

        if (pService->Status.dwCurrentState == SERVICE_STOPPED || pService->lpImage == NULL)
            ServiceStatus->dwProcessId = 0;
        else
            ServiceStatus->dwProcessId = pService->lpImage->dwProcessId;

        ServiceStatus->dwServiceFlags = 0;

        if (pService->bDeleted && !(dwTriggered & SCM_NOTIFY_CREATE_DELETE))
            dwStatus = ERROR_SERVICE_MARKED_FOR_DELETE;
    }
    else
    {
        RtlZeroMemory(ServiceStatus, sizeof(*ServiceStatus));
    }

    Block->Params.dwNotificationStatus = dwStatus;
    Block->Params.dwNotificationTriggered = dwTriggered;
    Block->Params.pszServiceNames = pszNames;

    if (Block->Queue != NULL)
    {
        InsertTailList(&Block->Queue->CompletedList, &Block->Entry);
        Block->Queue->CompletedCount++;
        Block->dwFlags |= SCM_BLOCK_IN_QUEUE;
        SetEvent(Block->Queue->hEvent);
        return;
    }

    dwError = ScmQueueNotifyApc(Block);
    if (dwError == ERROR_SUCCESS)
    {
        Block->dwFlags |= SCM_BLOCK_APC_QUEUED;
    }
    else
    {
        DPRINT1("Notification APC for process %lu failed (Error %lu)\n",
                Block->dwClientPid, dwError);
    }
}


/**
 * @brief
 * Builds the name list for one created or deleted service. Created names start with a slash.
 */
static
PWSTR
ScmMakeServiceNameEntry(
    _In_ PCWSTR pszName,
    _In_ DWORD dwEvent)
{
    SIZE_T cbNames;
    PWSTR pszNames;

    cbNames = (wcslen(pszName) + 3) * sizeof(WCHAR);
    pszNames = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbNames);
    if (pszNames == NULL)
        return NULL;

    StringCbCopyW(pszNames, cbNames, (dwEvent == SCM_EVENT_CREATED) ? L"/" : L"");
    StringCbCatW(pszNames, cbNames, pszName);
    StringCbCatW(pszNames, cbNames, L"\\");
    return pszNames;
}


/**
 * @brief
 * Tells whether a sequence a handle last saw fell out of the history.
 */
static
BOOL
ScmIsHandleLagging(
    _In_ DWORD dwLastSequence)
{
    if (ScmCreateDeleteCacheCount == 0)
        return FALSE;

    if (ScmCacheOldest <= ScmCacheNewest)
        return (dwLastSequence < ScmCacheOldest || dwLastSequence > ScmCacheNewest);

    /* The history wrapped */
    return (dwLastSequence < ScmCacheOldest && dwLastSequence > ScmCacheNewest);
}


/**
 * @brief
 * Collects the services created or deleted since a manager handle last got a notification.
 *
 * @return
 * TRUE when the block should fire, with *pdwStatus set if the history no longer reaches back.
 */
static
BOOL
ScmCollectCreateDeleteHistory(
    _In_ DWORD dwMask,
    _In_ DWORD dwLastSequence,
    _Out_ PWSTR *ppszNames,
    _Out_ PDWORD pdwStatus,
    _Out_ PDWORD pdwTriggered)
{
    PSCM_CREATE_DELETE_ENTRY Entry;
    PLIST_ENTRY ListEntry;
    PLIST_ENTRY FirstNew = NULL;
    DWORD dwWanted = 0;
    SIZE_T cbNames = 0;
    PWSTR pszNames;

    *ppszNames = NULL;
    *pdwStatus = ERROR_SUCCESS;
    *pdwTriggered = 0;

    if ((dwMask & SCM_NOTIFY_CREATE_DELETE) == SERVICE_NOTIFY_CREATED)
        dwWanted = SCM_EVENT_CREATED;
    else if ((dwMask & SCM_NOTIFY_CREATE_DELETE) == SERVICE_NOTIFY_DELETED)
        dwWanted = SCM_EVENT_DELETED;

    if (ScmIsHandleLagging(dwLastSequence))
    {
        *pdwStatus = ERROR_SERVICE_NOTIFY_CLIENT_LAGGING;
        return TRUE;
    }

    for (ListEntry = ScmCreateDeleteCache.Flink; ListEntry != &ScmCreateDeleteCache; ListEntry = ListEntry->Flink)
    {
        Entry = CONTAINING_RECORD(ListEntry, SCM_CREATE_DELETE_ENTRY, Entry);

        if (FirstNew == NULL)
        {
            if (Entry->dwSequence == dwLastSequence)
                FirstNew = ListEntry->Flink;
            continue;
        }

        if (dwWanted == 0 || Entry->dwEvent == dwWanted)
            cbNames += (wcslen(Entry->szServiceName) + 2) * sizeof(WCHAR);
    }

    if (cbNames == 0)
        return FALSE;

    cbNames += sizeof(WCHAR);
    pszNames = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbNames);
    if (pszNames == NULL)
    {
        *pdwStatus = ERROR_NOT_ENOUGH_MEMORY;
        return TRUE;
    }

    for (ListEntry = FirstNew; ListEntry != &ScmCreateDeleteCache; ListEntry = ListEntry->Flink)
    {
        Entry = CONTAINING_RECORD(ListEntry, SCM_CREATE_DELETE_ENTRY, Entry);
        if (dwWanted != 0 && Entry->dwEvent != dwWanted)
            continue;

        if (Entry->dwEvent == SCM_EVENT_CREATED)
            StringCbCatW(pszNames, cbNames, L"/");
        StringCbCatW(pszNames, cbNames, Entry->szServiceName);
        StringCbCatW(pszNames, cbNames, L"\\");
        *pdwTriggered |= ScmNotifyEventMask(Entry->dwEvent);
    }

    *ppszNames = pszNames;
    return TRUE;
}


static
VOID
ScmFlushCreateDeleteCache(VOID)
{
    PSCM_CREATE_DELETE_ENTRY Entry;

    while (!IsListEmpty(&ScmCreateDeleteCache))
    {
        Entry = CONTAINING_RECORD(RemoveHeadList(&ScmCreateDeleteCache), SCM_CREATE_DELETE_ENTRY, Entry);
        HeapFree(GetProcessHeap(), 0, Entry);
    }

    ScmCreateDeleteCacheCount = 0;
    ScmCacheOldest = 0;
    ScmCacheNewest = 0;
}


/**
 * @brief
 * Keeps a created or deleted service for manager handles that are between registrations.
 */
static
VOID
ScmRememberCreateDelete(
    _In_ PCWSTR pszName,
    _In_ DWORD dwEvent,
    _In_ DWORD dwSequence)
{
    PSCM_CREATE_DELETE_ENTRY Entry;
    SIZE_T cchName;

    /* Every handle that tracks this history is waiting and got the event already */
    if (ScmCreateDeleteRequests == ScmCreateDeleteHandles || ScmMaxCreateDeleteCache == 0)
    {
        ScmFlushCreateDeleteCache();
        return;
    }

    if (ScmCreateDeleteCacheCount >= ScmMaxCreateDeleteCache)
    {
        Entry = CONTAINING_RECORD(RemoveHeadList(&ScmCreateDeleteCache), SCM_CREATE_DELETE_ENTRY, Entry);
        HeapFree(GetProcessHeap(), 0, Entry);
        ScmCreateDeleteCacheCount--;

        if (!IsListEmpty(&ScmCreateDeleteCache))
        {
            Entry = CONTAINING_RECORD(ScmCreateDeleteCache.Flink, SCM_CREATE_DELETE_ENTRY, Entry);
            ScmCacheOldest = Entry->dwSequence;
        }
    }

    cchName = wcslen(pszName) + 1;
    Entry = HeapAlloc(GetProcessHeap(), 0, FIELD_OFFSET(SCM_CREATE_DELETE_ENTRY, szServiceName[cchName]));
    if (Entry == NULL)
        return;

    Entry->dwSequence = dwSequence;
    Entry->dwEvent = dwEvent;
    StringCchCopyW(Entry->szServiceName, cchName, pszName);
    InsertTailList(&ScmCreateDeleteCache, &Entry->Entry);

    if (ScmCreateDeleteCacheCount++ == 0)
        ScmCacheOldest = dwSequence;
    ScmCacheNewest = dwSequence;
}


/**
 * @brief
 * Fires a block right away when what it waits for already happened.
 */
static
VOID
ScmCheckNewBlock(
    _Inout_ PSCM_NOTIFY_BLOCK Block)
{
    PSCM_HANDLE_NOTIFY Owner = Block->Owner;
    PWSTR pszNames;
    DWORD dwStatus;
    DWORD dwTriggered;

    if (Block->pService == NULL)
    {
        /* The first registration only sets where the history starts */
        if (Owner->dwLastSequence == SCM_NO_SEQUENCE ||
            Owner->dwLastSequence == ScmCreateDeleteSequence)
        {
            return;
        }

        if (ScmCollectCreateDeleteHistory(Block->Params.dwNotifyMask,
                                          Owner->dwLastSequence,
                                          &pszNames,
                                          &dwStatus,
                                          &dwTriggered))
        {
            ScmCompleteBlock(Block, NULL, ScmCreateDeleteSequence, dwTriggered, dwStatus, pszNames);
        }

        return;
    }

    /* The handle already got this state */
    if (Owner->dwLastSequence == Block->pService->dwNotifySequence)
        return;

    dwTriggered = ScmNotifyEventMask(Block->pService->Status.dwCurrentState);
    if (Block->Params.dwNotifyMask & dwTriggered)
        ScmCompleteBlock(Block, Block->pService, Block->pService->dwNotifySequence, dwTriggered, ERROR_SUCCESS, NULL);
}


/**
 * @brief
 * Fires the blocks that wait on one service for this event.
 */
static
VOID
ScmPostServiceEvent(
    _In_ PSERVICE pService,
    _In_ DWORD dwEvent)
{
    PSCM_NOTIFY_BLOCK Block;
    PLIST_ENTRY ListEntry;
    DWORD dwTriggered;

    EnterCriticalSection(&ScmNotifyLock);

    ScmPublishStateEvent(pService, dwEvent);

    if (!ScmNotifyReady)
        goto done;

    pService->dwNotifySequence = ScmNextSequence(pService->dwNotifySequence);
    dwTriggered = ScmNotifyEventMask(dwEvent);

    ListEntry = ScmNotifyPendingList.Flink;
    while (ListEntry != &ScmNotifyPendingList)
    {
        Block = CONTAINING_RECORD(ListEntry, SCM_NOTIFY_BLOCK, Entry);
        ListEntry = ListEntry->Flink;

        if (Block->pService != pService || Block->Owner == NULL)
            continue;

        if (Block->Owner->dwLastSequence == pService->dwNotifySequence)
            continue;

        if (Block->Params.dwNotifyMask & dwTriggered)
            ScmCompleteBlock(Block, pService, pService->dwNotifySequence, dwTriggered, ERROR_SUCCESS, NULL);
    }

done:
    LeaveCriticalSection(&ScmNotifyLock);
}


/**
 * @brief
 * Reports the current state of a service. The caller holds the database lock.
 */
VOID
ScmNotifyServiceStatus(
    _In_ PSERVICE pService)
{
    ScmPostServiceEvent(pService, pService->Status.dwCurrentState);
}


/**
 * @brief
 * Reports that a service was marked for delete. The caller holds the database lock.
 */
VOID
ScmNotifyDeletePending(
    _In_ PSERVICE pService)
{
    ScmPostServiceEvent(pService, SCM_EVENT_DELETE_PENDING);
}


/**
 * @brief
 * Reports a created or deleted service to manager handles. The caller holds the database lock.
 */
VOID
ScmNotifyCreateDelete(
    _In_ PSERVICE pService,
    _In_ BOOL bCreated)
{
    PSCM_NOTIFY_BLOCK Block;
    PLIST_ENTRY ListEntry;
    DWORD dwEvent = bCreated ? SCM_EVENT_CREATED : SCM_EVENT_DELETED;
    DWORD dwTriggered = ScmNotifyEventMask(dwEvent);
    PWSTR pszNames;

    EnterCriticalSection(&ScmNotifyLock);

    ScmPublishStateEvent(pService, dwEvent);

    if (!ScmNotifyReady)
        goto done;

    ScmCreateDeleteSequence = ScmNextSequence(ScmCreateDeleteSequence);

    ListEntry = ScmNotifyPendingList.Flink;
    while (ListEntry != &ScmNotifyPendingList)
    {
        Block = CONTAINING_RECORD(ListEntry, SCM_NOTIFY_BLOCK, Entry);
        ListEntry = ListEntry->Flink;

        if (Block->pService != NULL || Block->Owner == NULL)
            continue;

        if (Block->Owner->dwLastSequence == ScmCreateDeleteSequence ||
            !(Block->Params.dwNotifyMask & dwTriggered))
        {
            continue;
        }

        pszNames = ScmMakeServiceNameEntry(pService->lpServiceName, dwEvent);
        ScmCompleteBlock(Block,
                         pService,
                         ScmCreateDeleteSequence,
                         dwTriggered,
                         pszNames ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY,
                         pszNames);
    }

    ScmRememberCreateDelete(pService->lpServiceName, dwEvent, ScmCreateDeleteSequence);

done:
    LeaveCriticalSection(&ScmNotifyLock);
}


static
PSCM_NOTIFY_QUEUE
ScmFindNotifyQueue(
    _In_ const GUID *ClientGuid)
{
    PSCM_NOTIFY_QUEUE Queue;
    PLIST_ENTRY ListEntry;

    for (ListEntry = ScmNotifyQueueList.Flink; ListEntry != &ScmNotifyQueueList; ListEntry = ListEntry->Flink)
    {
        Queue = CONTAINING_RECORD(ListEntry, SCM_NOTIFY_QUEUE, QueueEntry);
        if (IsEqualGUID(&Queue->ClientGuid, ClientGuid))
            return Queue;
    }

    return NULL;
}


static
VOID
ScmFreeNotifyQueue(
    _In_ PSCM_NOTIFY_QUEUE Queue)
{
    PSCM_NOTIFY_BLOCK Block;

    while (!IsListEmpty(&Queue->CompletedList))
    {
        Block = CONTAINING_RECORD(RemoveHeadList(&Queue->CompletedList), SCM_NOTIFY_BLOCK, Entry);
        if (Block->Owner != NULL)
            Block->Owner->Block = NULL;
        ScmFreeBlock(Block);
    }

    if (Queue->hEvent != NULL)
        CloseHandle(Queue->hEvent);

    Queue->Tag = 0;
    HeapFree(GetProcessHeap(), 0, Queue);
}


/**
 * @brief
 * Takes a queue out of the queue list and wakes whoever waits for its results.
 */
static
VOID
ScmUnlinkNotifyQueue(
    _Inout_ PSCM_NOTIFY_QUEUE Queue)
{
    if (IsListEmpty(&Queue->QueueEntry))
        return;

    RemoveEntryList(&Queue->QueueEntry);
    InitializeListHead(&Queue->QueueEntry);
    ScmNotifyQueueCount--;
    SetEvent(Queue->hEvent);
}


/**
 * @brief
 * Checks a registration the way the manager does before it accepts one.
 */
static
DWORD
ScmValidateRegistration(
    _In_opt_ PSCM_HANDLE_NOTIFY HandleNotify,
    _In_ BOOL bManager,
    _In_ PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 pParams,
    _In_ const GUID *pClientId,
    _Out_ PDWORD pdwClientPid,
    _Out_ PBOOL pbLocal)
{
    static const UCHAR Zero[16] = { 0 };
    DWORD dwMask = pParams->dwNotifyMask;
    FILETIME CreationTime;
    FILETIME Unused;
    ULARGE_INTEGER Created;
    ULONGLONG ClientId;
    HANDLE hProcess = NULL;
    ULONG ClientPid = 0;
    unsigned int bLocal = FALSE;
    DWORD dwError = ERROR_SUCCESS;

    *pdwClientPid = 0;
    *pbLocal = FALSE;

    /* One outstanding notification per handle */
    if (HandleNotify != NULL && HandleNotify->Block != NULL)
    {
        if (RtlCompareMemory(pParams->CallbackParamAddressArray,
                             HandleNotify->Block->Params.CallbackParamAddressArray,
                             sizeof(pParams->CallbackParamAddressArray)) == sizeof(pParams->CallbackParamAddressArray))
        {
            return ERROR_DUPLICATE_TAG;
        }

        return ERROR_ALREADY_REGISTERED;
    }

    if ((dwMask & SCM_NOTIFY_ALL_EVENTS) == 0)
        return ERROR_INVALID_PARAMETER;

    if ((dwMask & SCM_NOTIFY_CREATE_DELETE) && (dwMask & SCM_NOTIFY_SERVICE_EVENTS))
        return ERROR_INVALID_PARAMETER;

    /* Created and deleted come from manager handles, the rest from service handles */
    if (bManager ? (dwMask & SCM_NOTIFY_SERVICE_EVENTS) : (dwMask & SCM_NOTIFY_CREATE_DELETE))
        return ERROR_INVALID_HANDLE;

    if (RtlCompareMemory(pParams->CallbackParamAddressArray, Zero, sizeof(Zero)) == sizeof(Zero))
        return ERROR_INVALID_PARAMETER;

    /* Local callers get an APC on their thread, remote ones a result queue */
    dwError = I_RpcBindingIsClientLocal(NULL, &bLocal);
    if (dwError != RPC_S_OK)
        return dwError;

    if (HandleNotify != NULL)
    {
        if ((HandleNotify->dwFlags & SCM_HANDLE_LOCAL) && !bLocal)
            return ERROR_INVALID_PARAMETER;

        if ((HandleNotify->dwFlags & SCM_HANDLE_QUEUED) && bLocal)
            return ERROR_INVALID_PARAMETER;
    }

    if (!bLocal)
        return ERROR_SUCCESS;

    if (RtlCompareMemory(pParams->CallbackAddressArray, Zero, sizeof(Zero)) == sizeof(Zero))
        return ERROR_INVALID_PARAMETER;

    dwError = I_RpcOpenClientProcess(NULL, PROCESS_QUERY_INFORMATION, &hProcess);
    if (dwError != RPC_S_OK)
        return dwError;

    ClientPid = GetProcessId(hProcess);
    if (ClientPid == 0)
    {
        dwError = GetLastError();
        goto done;
    }

    if (!GetProcessTimes(hProcess, &CreationTime, &Unused, &Unused, &Unused))
    {
        dwError = GetLastError();
        goto done;
    }

    /* A local client sends its creation time in place of a GUID */
    RtlCopyMemory(&ClientId, pClientId, sizeof(ClientId));
    Created.LowPart = CreationTime.dwLowDateTime;
    Created.HighPart = CreationTime.dwHighDateTime;
    if (Created.QuadPart != ClientId)
    {
        dwError = ERROR_PROCESS_ABORTED;
        goto done;
    }

    dwError = ScmOpenClientThread(ClientPid, (DWORD)pParams->ullThreadId, NULL);
    if (dwError != ERROR_SUCCESS)
        goto done;

    *pdwClientPid = ClientPid;
    *pbLocal = TRUE;

done:
    if (hProcess != NULL)
        CloseHandle(hProcess);

    return dwError;
}


/**
 * @brief
 * Queues a status change request for a service or manager handle.
 *
 * @param[in,out] ppHandleNotify
 * Notify state of the handle, made on first use and freed by ScmNotifyHandleClosed.
 *
 * @param[in] pService
 * The service, or NULL for a manager handle.
 */
DWORD
ScmNotifyRegister(
    _Inout_ PSCM_HANDLE_NOTIFY *ppHandleNotify,
    _In_opt_ PSERVICE pService,
    _In_ DWORD dwInfoLevel,
    _In_ PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 pParams,
    _In_ const GUID *pClientId,
    _Out_ GUID *pScmGuid,
    _Out_ PBOOL pbCreateQueue,
    _Out_ PVOID *ppContext)
{
    PSCM_HANDLE_NOTIFY HandleNotify;
    PSCM_HANDLE_NOTIFY NewHandleNotify = NULL;
    PSCM_NOTIFY_CONTEXT Context = NULL;
    PSCM_NOTIFY_BLOCK Block = NULL;
    PSCM_NOTIFY_QUEUE Queue = NULL;
    BOOL bQueueCreated = FALSE;
    BOOL bLocal = FALSE;
    DWORD dwClientPid = 0;
    DWORD dwError;

    *pbCreateQueue = FALSE;
    *ppContext = NULL;

    EnterCriticalSection(&ScmNotifyLock);

    HandleNotify = *ppHandleNotify;

    dwError = ScmValidateRegistration(HandleNotify,
                                      (pService == NULL),
                                      pParams,
                                      pClientId,
                                      &dwClientPid,
                                      &bLocal);
    if (dwError != ERROR_SUCCESS)
        goto done;

    Context = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (Context == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    if (HandleNotify == NULL)
    {
        NewHandleNotify = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewHandleNotify));
        if (NewHandleNotify == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        NewHandleNotify->dwLastSequence = SCM_NO_SEQUENCE;
        HandleNotify = NewHandleNotify;
    }

    dwError = ScmNotifyStartup();
    if (dwError != ERROR_SUCCESS)
        goto done;

    /* A queue that its client closed takes no more requests */
    if (!bLocal && HandleNotify->Queue != NULL && IsListEmpty(&HandleNotify->Queue->QueueEntry))
    {
        dwError = ERROR_NOT_FOUND;
        goto done;
    }

    if (pService != NULL)
    {
        if (pService->Status.dwServiceType & SERVICE_DRIVER)
        {
            dwError = ERROR_INVALID_PARAMETER;
            goto done;
        }

        if (pService->bDeleted)
        {
            dwError = ERROR_SERVICE_MARKED_FOR_DELETE;
            goto done;
        }
    }

    if (ScmNotifyCount == ScmMaxNotifyRequests)
    {
        dwError = ERROR_OUT_OF_STRUCTURES;
        goto done;
    }

    Block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Block));
    if (Block == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    Block->Tag = SCM_NOTIFY_BLOCK_TAG;
    Block->dwInfoLevel = dwInfoLevel;
    Block->dwClientPid = dwClientPid;
    Block->Params = *pParams;
    Block->Params.dwNotificationStatus = ERROR_SUCCESS;
    Block->Params.pszServiceNames = NULL;
    Block->pService = pService;
    InitializeListHead(&Block->Entry);

    if (bLocal)
    {
        RtlCopyMemory(&Block->ClientCreateTime, pClientId, sizeof(Block->ClientCreateTime));
    }
    else
    {
        Queue = ScmFindNotifyQueue(pClientId);
        if (Queue == NULL)
        {
            if (HandleNotify->dwFlags & SCM_HANDLE_QUEUED)
            {
                dwError = ERROR_NOT_FOUND;
                goto done;
            }

            if (ScmNotifyQueueCount == ScmMaxRemoteQueues)
            {
                dwError = ERROR_OUT_OF_STRUCTURES;
                goto done;
            }

            Queue = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Queue));
            if (Queue == NULL)
            {
                dwError = ERROR_NOT_ENOUGH_MEMORY;
                goto done;
            }

            Queue->hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
            if (Queue->hEvent == NULL)
            {
                dwError = GetLastError();
                HeapFree(GetProcessHeap(), 0, Queue);
                Queue = NULL;
                goto done;
            }

            Queue->Tag = SCM_NOTIFY_QUEUE_TAG;
            Queue->ClientGuid = *pClientId;
            InitializeListHead(&Queue->CompletedList);
            InsertTailList(&ScmNotifyQueueList, &Queue->QueueEntry);
            ScmNotifyQueueCount++;
            bQueueCreated = TRUE;
        }

        Block->Queue = Queue;

        if (!(HandleNotify->dwFlags & SCM_HANDLE_QUEUED))
        {
            Queue->HandleCount++;
            HandleNotify->Queue = Queue;
        }
    }

    Block->Owner = HandleNotify;
    InsertTailList(&ScmNotifyPendingList, &Block->Entry);
    Block->dwFlags |= SCM_BLOCK_PENDING;
    ScmNotifyCount++;

    if (pService == NULL)
    {
        if (!(HandleNotify->dwFlags & SCM_HANDLE_CREATE_DELETE))
        {
            HandleNotify->dwFlags |= SCM_HANDLE_CREATE_DELETE;
            ScmCreateDeleteHandles++;
        }

        ScmCreateDeleteRequests++;
    }

    HandleNotify->Block = Block;
    *ppHandleNotify = HandleNotify;
    NewHandleNotify = NULL;

    if (Queue != NULL)
    {
        HandleNotify->dwFlags |= SCM_HANDLE_QUEUED;
        Context->Tag = SCM_NOTIFY_QUEUE_TAG;

        /* Only the call that made the queue gets a handle to read it */
        if (bQueueCreated)
        {
            Context->Object = Queue;
            *pbCreateQueue = TRUE;
        }
    }
    else
    {
        HandleNotify->dwFlags |= SCM_HANDLE_LOCAL;
        Context->Tag = SCM_NOTIFY_BLOCK_TAG;
        Context->Object = Block;
    }

    *ppContext = Context;
    Context = NULL;

    if (bLocal)
        RtlZeroMemory(pScmGuid, sizeof(*pScmGuid));
    else
        *pScmGuid = ScmProcessGuid;

    ScmCheckNewBlock(Block);
    Block = NULL;

done:
    if (Block != NULL)
        HeapFree(GetProcessHeap(), 0, Block);

    if (NewHandleNotify != NULL)
        HeapFree(GetProcessHeap(), 0, NewHandleNotify);

    if (Context != NULL)
        HeapFree(GetProcessHeap(), 0, Context);

    LeaveCriticalSection(&ScmNotifyLock);
    return dwError;
}


/**
 * @brief
 * Copies a finished block into a result list entry.
 */
static
PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2
ScmTakeBlockResult(
    _Inout_ PSCM_NOTIFY_BLOCK Block)
{
    PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Result;

    Result = midl_user_allocate(sizeof(*Result));
    if (Result == NULL)
        return NULL;

    *Result = Block->Params;

    /* Level 1 has no names to send back */
    if (Block->dwInfoLevel < SERVICE_NOTIFY_STATUS_CHANGE_2 && Result->pszServiceNames != NULL)
    {
        HeapFree(GetProcessHeap(), 0, Result->pszServiceNames);
        Result->pszServiceNames = NULL;
    }

    Block->Params.pszServiceNames = NULL;
    return Result;
}


static
VOID
ScmFreeResultList(
    _In_ PSC_RPC_NOTIFY_PARAMS_LIST List)
{
    PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    DWORD i;

    for (i = 0; i < List->cElements; i++)
    {
        Params = List->NotifyParamsArray[i].pStatusChangeParam2;
        if (Params == NULL)
            continue;

        if (Params->pszServiceNames != NULL)
            HeapFree(GetProcessHeap(), 0, Params->pszServiceNames);
        midl_user_free(Params);
    }

    midl_user_free(List);
}


/**
 * @brief
 * Moves every finished block of a queue into one result list.
 */
static
DWORD
ScmDrainNotifyQueue(
    _Inout_ PSCM_NOTIFY_QUEUE Queue,
    _Out_ PSC_RPC_NOTIFY_PARAMS_LIST *ppList)
{
    PSC_RPC_NOTIFY_PARAMS_LIST List;
    PSCM_NOTIFY_BLOCK Block;
    DWORD dwCount = Queue->CompletedCount;
    DWORD i;

    List = midl_user_allocate(FIELD_OFFSET(SC_RPC_NOTIFY_PARAMS_LIST, NotifyParamsArray[dwCount]));
    if (List == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    for (i = 0; i < dwCount; i++)
    {
        Block = CONTAINING_RECORD(Queue->CompletedList.Flink, SCM_NOTIFY_BLOCK, Entry);

        List->NotifyParamsArray[i].pStatusChangeParam2 = ScmTakeBlockResult(Block);
        if (List->NotifyParamsArray[i].pStatusChangeParam2 == NULL)
        {
            List->cElements = i;
            ScmFreeResultList(List);
            return ERROR_NOT_ENOUGH_MEMORY;
        }

        List->NotifyParamsArray[i].dwInfoLevel = Block->dwInfoLevel;
        List->cElements = i + 1;

        RemoveEntryList(&Block->Entry);
        Queue->CompletedCount--;
        if (Block->Owner != NULL)
            Block->Owner->Block = NULL;
        ScmFreeBlock(Block);
    }

    ResetEvent(Queue->hEvent);
    *ppList = List;
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Returns the results behind a notify handle. A queue handle waits until it has some.
 */
DWORD
ScmNotifyGetResults(
    _In_ PVOID ContextHandle,
    _Out_ PSC_RPC_NOTIFY_PARAMS_LIST *ppList)
{
    PSCM_NOTIFY_CONTEXT Context = ContextHandle;
    PSC_RPC_NOTIFY_PARAMS_LIST List;
    PSCM_NOTIFY_BLOCK Block;
    PSCM_NOTIFY_QUEUE Queue;
    HANDLE hEvent;
    DWORD dwError;

    *ppList = NULL;

    if (Context == NULL ||
        (Context->Tag != SCM_NOTIFY_BLOCK_TAG && Context->Tag != SCM_NOTIFY_QUEUE_TAG))
    {
        return ERROR_INVALID_HANDLE;
    }

    EnterCriticalSection(&ScmNotifyLock);

    if (Context->Tag == SCM_NOTIFY_BLOCK_TAG)
    {
        Block = Context->Object;

        List = midl_user_allocate(FIELD_OFFSET(SC_RPC_NOTIFY_PARAMS_LIST, NotifyParamsArray[1]));
        if (List == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        List->NotifyParamsArray[0].pStatusChangeParam2 = ScmTakeBlockResult(Block);
        if (List->NotifyParamsArray[0].pStatusChangeParam2 == NULL)
        {
            midl_user_free(List);
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        List->cElements = 1;
        List->NotifyParamsArray[0].dwInfoLevel = Block->dwInfoLevel;
        *ppList = List;
        dwError = ERROR_SUCCESS;
        goto done;
    }

    Queue = Context->Object;
    if (Queue == NULL)
    {
        dwError = ERROR_INVALID_HANDLE;
        goto done;
    }

    for (;;)
    {
        if (Queue->bContextClosed || IsListEmpty(&Queue->QueueEntry))
        {
            dwError = ERROR_REQUEST_ABORTED;
            break;
        }

        if (Queue->CompletedCount != 0)
        {
            dwError = ScmDrainNotifyQueue(Queue, ppList);
            break;
        }

        /* Results come with a later status change */
        hEvent = Queue->hEvent;
        Queue->Waiters++;
        LeaveCriticalSection(&ScmNotifyLock);

        WaitForSingleObject(hEvent, INFINITE);

        EnterCriticalSection(&ScmNotifyLock);
        Queue->Waiters--;

        if (Queue->bContextClosed && Queue->Waiters == 0 && Queue->HandleCount == 0)
        {
            ScmFreeNotifyQueue(Queue);
            dwError = ERROR_REQUEST_ABORTED;
            break;
        }
    }

done:
    LeaveCriticalSection(&ScmNotifyLock);
    return dwError;
}


/**
 * @brief
 * Closes a notify handle.
 *
 * @param[out] pbApcFired
 * FALSE when the callback was never queued, so the client must free its own block.
 */
DWORD
ScmNotifyClose(
    _Inout_ PVOID *pContextHandle,
    _Out_ PBOOL pbApcFired)
{
    PSCM_NOTIFY_CONTEXT Context = *pContextHandle;
    PSCM_NOTIFY_BLOCK Block;
    PSCM_NOTIFY_QUEUE Queue;

    if (Context == NULL ||
        (Context->Tag != SCM_NOTIFY_BLOCK_TAG && Context->Tag != SCM_NOTIFY_QUEUE_TAG))
    {
        return ERROR_INVALID_HANDLE;
    }

    *pbApcFired = TRUE;

    EnterCriticalSection(&ScmNotifyLock);

    if (Context->Tag == SCM_NOTIFY_BLOCK_TAG)
    {
        Block = Context->Object;
        if (Block != NULL)
        {
            if (Block->Owner != NULL)
            {
                ScmRemovePendingBlock(Block);
                Block->Owner->Block = NULL;
            }

            if (!(Block->dwFlags & SCM_BLOCK_APC_QUEUED))
                *pbApcFired = FALSE;

            ScmFreeBlock(Block);
        }
    }
    else
    {
        Queue = Context->Object;
        if (Queue != NULL)
        {
            ScmUnlinkNotifyQueue(Queue);

            /* Handles that still point at the queue keep it until they close */
            if (Queue->HandleCount == 0)
            {
                Queue->bContextClosed = TRUE;
                SetEvent(Queue->hEvent);
                if (Queue->Waiters == 0)
                    ScmFreeNotifyQueue(Queue);
            }
        }
    }

    Context->Tag = 0;
    HeapFree(GetProcessHeap(), 0, Context);
    *pContextHandle = NULL;

    LeaveCriticalSection(&ScmNotifyLock);
    return ERROR_SUCCESS;
}


/**
 * @brief
 * Drops the notify state of a service or manager handle that is being closed.
 *
 * @return
 * ERROR_SUCCESS, or one of the close results that tell the client its remote request went away.
 */
DWORD
ScmNotifyHandleClosed(
    _Inout_ PSCM_HANDLE_NOTIFY *ppHandleNotify,
    _In_ BOOL bManager)
{
    PSCM_HANDLE_NOTIFY HandleNotify = *ppHandleNotify;
    PSCM_NOTIFY_BLOCK Block;
    PSCM_NOTIFY_QUEUE Queue;
    DWORD dwResult = ERROR_SUCCESS;

    if (HandleNotify == NULL)
        return ERROR_SUCCESS;

    EnterCriticalSection(&ScmNotifyLock);

    if (bManager && (HandleNotify->dwFlags & SCM_HANDLE_CREATE_DELETE))
        ScmCreateDeleteHandles--;

    Block = HandleNotify->Block;
    if (Block != NULL)
    {
        if (Block->dwFlags & SCM_BLOCK_PENDING)
        {
            ScmRemovePendingBlock(Block);
        }
        else if (Block->dwFlags & SCM_BLOCK_IN_QUEUE)
        {
            RemoveEntryList(&Block->Entry);
            InitializeListHead(&Block->Entry);
            Block->Queue->CompletedCount--;
        }

        Block->Owner = NULL;
        Block->pService = NULL;
        HandleNotify->Block = NULL;
    }

    Queue = HandleNotify->Queue;
    if (Queue != NULL)
    {
        /* Queued blocks have no notify handle of their own */
        if (Block != NULL)
        {
            ScmFreeBlock(Block);
            dwResult = SCM_CLOSE_NOTIFY_BLOCK_GONE;
        }

        if (--Queue->HandleCount == 0)
        {
            dwResult = SCM_CLOSE_NOTIFY_QUEUE_GONE;

            if (!IsListEmpty(&Queue->QueueEntry))
            {
                /* The client still holds the queue handle and gets ERROR_REQUEST_ABORTED */
                ScmUnlinkNotifyQueue(Queue);
            }
            else
            {
                Queue->bContextClosed = TRUE;
                SetEvent(Queue->hEvent);
                if (Queue->Waiters == 0)
                    ScmFreeNotifyQueue(Queue);
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, HandleNotify);
    *ppHandleNotify = NULL;

    LeaveCriticalSection(&ScmNotifyLock);
    return dwResult;
}

/* EOF */
