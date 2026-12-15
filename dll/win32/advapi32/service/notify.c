/*
 * PROJECT:     ReactOS advapi32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service status change notifications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <advapi32.h>
#include <ndk/kefuncs.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/* GLOBALS *******************************************************************/

#define SC_NOTIFY_TAG               0x6E436353  /* 'ScCn' */
#define SC_LIGHT_NOTIFY_TAG         0x6E4C6353  /* 'ScLn' */

/* RI_ScQueryServiceConfig level that returns the status state name of a service */
#define SC_STATE_NAME_STATUS        3

/* Request flags */
#define SC_NOTIFY_IN_RPC            0x1
#define SC_NOTIFY_FIRE_LATER        0x2
#define SC_NOTIFY_ANSI              0x4
#define SC_NOTIFY_NO_MODULE         0x8

/* Result list flags */
#define SC_LIST_LOCAL               0x1

#define SC_NOTIFY_CREATE_DELETE     (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)
#define SC_NOTIFY_SERVICE_EVENTS    (0x7F | SERVICE_NOTIFY_DELETE_PENDING)
#define SC_NOTIFY_ALL_EVENTS        (SC_NOTIFY_CREATE_DELETE | SC_NOTIFY_SERVICE_EVENTS)

/* How long a close waits for a result thread of a closed queue */
#define SC_QUEUE_THREAD_WAIT_MS     120000

typedef struct _SC_NOTIFY_LIST SC_NOTIFY_LIST, *PSC_NOTIFY_LIST;

typedef struct _SC_CLIENT_NOTIFY
{
    DWORD Tag;
    DWORD dwFlags;
    PSERVICE_NOTIFY_2W pBuffer;
    LIST_ENTRY Entry;
    PSC_NOTIFY_LIST List;
    SC_HANDLE hService;
    SC_NOTIFY_RPC_HANDLE hNotify;
    HANDLE hThread;
    DWORD dwSequence;
} SC_CLIENT_NOTIFY, *PSC_CLIENT_NOTIFY;

/* Requests that wait on one manager. The local one has a nil GUID and no thread. */
struct _SC_NOTIFY_LIST
{
    LIST_ENTRY ListEntry;
    LIST_ENTRY Requests;
    GUID ScmGuid;
    DWORD dwFlags;
    DWORD dwThreadId;
    SC_NOTIFY_RPC_HANDLE hQueue;
    LONG Busy;
};

typedef struct _SC_PENDING_CALLBACK
{
    LIST_ENTRY Entry;
    SC_HANDLE hService;
    DWORD dwThreadId;
} SC_PENDING_CALLBACK, *PSC_PENDING_CALLBACK;

/* A local status request that watches the WNF state name of its service */
typedef struct _SC_LIGHT_NOTIFY
{
    DWORD Tag;
    LIST_ENTRY Entry;
    PVOID Subscription;
    WNF_CHANGE_STAMP ChangeStamp;
    SC_HANDLE hService;
    DWORD dwThreadId;
    HANDLE hThread;
    DWORD dwNotifyMask;
    PSERVICE_NOTIFY_2W pBuffer;
    SERVICE_STATUS_PROCESS Status;
    DWORD dwError;
    DWORD dwTriggered;
    BOOL bDeleted;
    BOOL bApcQueued;
    BOOL bInCallback;
    BOOL bFreeLater;
} SC_LIGHT_NOTIFY, *PSC_LIGHT_NOTIFY;

static RTL_CRITICAL_SECTION ScNotifyLock;
static BOOL ScNotifyInitialized = FALSE;
static GUID ScClientProcessGuid;
static DWORD ScNotifySequence = 0;
static LIST_ENTRY ScNotifyLists;
static LIST_ENTRY ScDeliveredRequests;
static LIST_ENTRY ScPendingCallbacks;
static LIST_ENTRY ScLightRequests;

/* Marks requests whose results already went to their thread */
static SC_NOTIFY_LIST ScDeliveredList;

/* FUNCTIONS *****************************************************************/

VOID
ScNotifyProcessAttach(VOID)
{
    RtlInitializeCriticalSection(&ScNotifyLock);
    InitializeListHead(&ScNotifyLists);
    InitializeListHead(&ScDeliveredRequests);
    InitializeListHead(&ScPendingCallbacks);
    InitializeListHead(&ScLightRequests);
    InitializeListHead(&ScDeliveredList.Requests);
}


static
DWORD
ScInitializeNotify(VOID)
{
    RPC_STATUS Status = RPC_S_OK;

    if (ScNotifyInitialized)
        return ERROR_SUCCESS;

    RtlEnterCriticalSection(&ScNotifyLock);
    if (!ScNotifyInitialized)
    {
        Status = UuidCreate(&ScClientProcessGuid);
        if (Status == RPC_S_OK)
            ScNotifyInitialized = TRUE;
    }
    RtlLeaveCriticalSection(&ScNotifyLock);

    return Status;
}


/**
 * @brief
 * Tells whether a handle talks to the manager over LRPC, which means the local machine.
 */
static
DWORD
ScIsLrpcHandle(
    _In_ SC_HANDLE hService,
    _Out_ PBOOL pbLrpc)
{
    RPC_BINDING_HANDLE hBinding = NULL;
    RPC_WSTR pszBinding = NULL;
    RPC_WSTR pszProtseq = NULL;
    RPC_STATUS Status;

    *pbLrpc = FALSE;

    RpcTryExcept
    {
        hBinding = NDRCContextBinding((NDR_CCONTEXT)hService);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = RpcExceptionCode();
        hBinding = NULL;
    }
    RpcEndExcept;

    if (hBinding == NULL)
        return ERROR_INVALID_HANDLE;

    Status = RpcBindingToStringBindingW(hBinding, &pszBinding);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcStringBindingParseW(pszBinding, NULL, &pszProtseq, NULL, NULL, NULL);
    RpcStringFreeW(&pszBinding);
    if (Status != RPC_S_OK)
        return Status;

    *pbLrpc = (_wcsicmp((PCWSTR)pszProtseq, L"ncalrpc") == 0);
    RpcStringFreeW(&pszProtseq);
    return ERROR_SUCCESS;
}


static
VOID
ScFreeRequest(
    _In_ PSC_CLIENT_NOTIFY Notify)
{
    RemoveEntryList(&Notify->Entry);

    if (Notify->hThread != NULL)
        CloseHandle(Notify->hThread);

    Notify->Tag = 0;
    LocalFree(Notify);
}


static
VOID
ScCloseNotifyContext(
    _Inout_ SC_NOTIFY_RPC_HANDLE *phNotify,
    _Out_opt_ PBOOL pbApcFired)
{
    BOOL bApcFired = TRUE;
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RCloseNotifyHandle(phNotify, &bApcFired);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = ScmRpcStatusToWinError(RpcExceptionCode());
    }
    RpcEndExcept;

    if (dwError != ERROR_SUCCESS)
        RpcSmDestroyClientContext((void **)phNotify);

    *phNotify = NULL;

    if (pbApcFired != NULL)
        *pbApcFired = bApcFired;
}


static
VOID
ScFreeResultList(
    _In_opt_ PSC_RPC_NOTIFY_PARAMS_LIST List)
{
    PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    DWORD i;

    if (List == NULL)
        return;

    for (i = 0; i < List->cElements; i++)
    {
        Params = List->NotifyParamsArray[i].pStatusChangeParam2;
        if (Params == NULL)
            continue;

        if (List->NotifyParamsArray[i].dwInfoLevel >= SERVICE_NOTIFY_STATUS_CHANGE_2 &&
            Params->pszServiceNames != NULL)
        {
            midl_user_free(Params->pszServiceNames);
        }

        midl_user_free(Params);
    }

    midl_user_free(List);
}


/**
 * @brief
 * Hands created and deleted names to the caller as a LocalAlloc multi string.
 */
static
VOID
ScStoreServiceNames(
    _Inout_ PSC_CLIENT_NOTIFY Notify,
    _Inout_ PWSTR *ppszNames,
    _In_ DWORD dwTriggered)
{
    PSERVICE_NOTIFY_2W pBuffer = Notify->pBuffer;
    PWSTR pszCopy;
    PSTR pszAnsi;
    SIZE_T cbNames;
    SIZE_T i;

    pBuffer->dwNotificationTriggered = dwTriggered;
    pBuffer->pszServiceNames = NULL;

    if (*ppszNames == NULL)
        return;

    cbNames = (wcslen(*ppszNames) + 1) * sizeof(WCHAR);
    pszCopy = LocalAlloc(LMEM_FIXED, cbNames);
    if (pszCopy == NULL)
    {
        pBuffer->dwNotificationStatus = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    RtlCopyMemory(pszCopy, *ppszNames, cbNames);

    if (Notify->dwFlags & SC_NOTIFY_ANSI)
    {
        /* Convert in place, the ANSI string never needs more bytes */
        pszAnsi = (PSTR)pszCopy;
        if (!WideCharToMultiByte(CP_ACP, 0, *ppszNames, -1, pszAnsi, (int)cbNames, NULL, NULL))
        {
            pBuffer->dwNotificationStatus = ERROR_NOT_ENOUGH_MEMORY;
            LocalFree(pszCopy);
            goto done;
        }

        for (i = 0; pszAnsi[i] != ANSI_NULL; i++)
        {
            if (pszAnsi[i] == '\\')
                pszAnsi[i] = ANSI_NULL;
        }
    }
    else
    {
        for (i = 0; pszCopy[i] != UNICODE_NULL; i++)
        {
            if (pszCopy[i] == L'\\')
                pszCopy[i] = UNICODE_NULL;
        }
    }

    pBuffer->pszServiceNames = pszCopy;

done:
    midl_user_free(*ppszNames);
    *ppszNames = NULL;
}


/**
 * @brief
 * Copies one result into the caller's SERVICE_NOTIFY buffer.
 */
static
VOID
ScStoreResult(
    _Inout_ PSC_CLIENT_NOTIFY Notify,
    _Inout_ LPSC_RPC_NOTIFY_PARAMS Result)
{
    PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params = Result->pStatusChangeParam2;

    Notify->pBuffer->dwNotificationStatus = Params->dwNotificationStatus;
    Notify->pBuffer->ServiceStatus = Params->ServiceStatus;

    if (Result->dwInfoLevel >= SERVICE_NOTIFY_STATUS_CHANGE_2)
        ScStoreServiceNames(Notify, &Params->pszServiceNames, Params->dwNotificationTriggered);
}


static
DWORD
ScGetNotifyResults(
    _In_ SC_NOTIFY_RPC_HANDLE hNotify,
    _Out_ PSC_RPC_NOTIFY_PARAMS_LIST *ppList)
{
    DWORD dwError;

    *ppList = NULL;

    RpcTryExcept
    {
        dwError = RGetNotifyResults(hNotify, ppList);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = ScmRpcStatusToWinError(RpcExceptionCode());
    }
    RpcEndExcept;

    return dwError;
}


/**
 * @brief
 * Calls the caller's callback for a request whose results arrived. Runs with the lock held.
 */
static
VOID
ScRunNotifyCallback(
    _Inout_ PSC_CLIENT_NOTIFY Notify)
{
    PSC_RPC_NOTIFY_PARAMS_LIST Results = NULL;
    PSC_PENDING_CALLBACK Pending;
    PSERVICE_NOTIFY_2W pBuffer = Notify->pBuffer;
    HMODULE hModule = NULL;
    BOOL bPinned = TRUE;
    DWORD dwError;

    /* The module that holds the callback may be gone by now */
    if (!(Notify->dwFlags & SC_NOTIFY_NO_MODULE))
    {
        bPinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                     (LPCWSTR)pBuffer->pfnNotifyCallback,
                                     &hModule);
    }

    /* A local request reads its own results */
    if ((Notify->List->dwFlags & SC_LIST_LOCAL) && Notify->hNotify != NULL)
    {
        if (bPinned)
        {
            dwError = ScGetNotifyResults(Notify->hNotify, &Results);
            pBuffer->dwNotificationStatus = dwError;
            if (dwError == ERROR_SUCCESS && Results != NULL && Results->cElements != 0)
                ScStoreResult(Notify, &Results->NotifyParamsArray[0]);
        }

        ScCloseNotifyContext(&Notify->hNotify, NULL);
    }

    if (bPinned)
    {
        Pending = LocalAlloc(LMEM_FIXED, sizeof(*Pending));
        if (Pending != NULL)
        {
            Pending->hService = Notify->hService;
            Pending->dwThreadId = GetCurrentThreadId();
            InsertTailList(&ScPendingCallbacks, &Pending->Entry);
            RtlLeaveCriticalSection(&ScNotifyLock);
        }

        pBuffer->pfnNotifyCallback(pBuffer);

        if (Pending != NULL)
        {
            RtlEnterCriticalSection(&ScNotifyLock);
            RemoveEntryList(&Pending->Entry);
            LocalFree(Pending);
        }
    }

    ScFreeResultList(Results);

    if (hModule != NULL)
        FreeLibrary(hModule);
}


/**
 * @brief
 * APC that runs on the thread that asked for the notification, once it waits alertably.
 */
static
VOID
NTAPI
ScNotifyApcRoutine(
    _In_ PVOID NormalContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PSC_CLIENT_NOTIFY Notify = NormalContext;

    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    RtlEnterCriticalSection(&ScNotifyLock);

    /* The request is still inside its own RPC, which fires it when done */
    if (Notify->dwFlags & SC_NOTIFY_IN_RPC)
    {
        Notify->dwFlags |= SC_NOTIFY_FIRE_LATER;
        RtlLeaveCriticalSection(&ScNotifyLock);
        return;
    }

    RemoveEntryList(&Notify->Entry);
    InitializeListHead(&Notify->Entry);

    if (Notify->pBuffer != NULL)
        ScRunNotifyCallback(Notify);

    ScFreeRequest(Notify);

    RtlLeaveCriticalSection(&ScNotifyLock);
}


/**
 * @brief
 * Moves a request whose results came in to its thread, or drops it if nobody waits anymore.
 */
static
VOID
ScDeliverRequest(
    _Inout_ PSC_CLIENT_NOTIFY Notify)
{
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    RemoveEntryList(&Notify->Entry);
    InitializeListHead(&Notify->Entry);

    if (Notify->pBuffer != NULL)
        Status = NtQueueApcThread(Notify->hThread, ScNotifyApcRoutine, Notify, NULL, NULL);

    if (!NT_SUCCESS(Status))
    {
        ScFreeRequest(Notify);
        return;
    }

    InsertTailList(&ScDeliveredRequests, &Notify->Entry);
    Notify->List = &ScDeliveredList;
    CloseHandle(Notify->hThread);
    Notify->hThread = NULL;
}


/**
 * @brief
 * Hands each result of a remote queue to the request it belongs to.
 */
static
VOID
ScDispatchResults(
    _In_ PSC_RPC_NOTIFY_PARAMS_LIST Results,
    _In_ PSC_NOTIFY_LIST List)
{
    PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    PSC_CLIENT_NOTIFY Notify;
    PSC_CLIENT_NOTIFY Target;
    PLIST_ENTRY ListEntry;
    DWORD i;

    for (i = 0; i < Results->cElements; i++)
    {
        Params = Results->NotifyParamsArray[i].pStatusChangeParam2;
        if (Params == NULL)
            continue;

        RtlCopyMemory(&Target, Params->CallbackParamAddressArray, sizeof(Target));

        RtlEnterCriticalSection(&ScNotifyLock);

        for (ListEntry = List->Requests.Flink; ListEntry != &List->Requests; ListEntry = ListEntry->Flink)
        {
            Notify = CONTAINING_RECORD(ListEntry, SC_CLIENT_NOTIFY, Entry);
            if (Notify != Target || Notify->dwSequence != Params->dwSequence)
                continue;

            if (Notify->pBuffer != NULL)
                ScStoreResult(Notify, &Results->NotifyParamsArray[i]);

            ScDeliverRequest(Notify);
            break;
        }

        RtlLeaveCriticalSection(&ScNotifyLock);
    }

    ScFreeResultList(Results);
}


/**
 * @brief
 * Drops requests of a remote list whose service handle was closed.
 */
static
VOID
ScCleanupNotifyList(
    _In_ PSC_NOTIFY_LIST List)
{
    PSC_CLIENT_NOTIFY Notify;
    PLIST_ENTRY ListEntry;

    RtlEnterCriticalSection(&ScNotifyLock);

    ListEntry = List->Requests.Flink;
    while (ListEntry != &List->Requests)
    {
        Notify = CONTAINING_RECORD(ListEntry, SC_CLIENT_NOTIFY, Entry);
        ListEntry = ListEntry->Flink;

        if (Notify->hService == NULL)
            ScFreeRequest(Notify);
    }

    RtlLeaveCriticalSection(&ScNotifyLock);
}


/**
 * @brief
 * Fails every request of a remote list whose queue went away, then frees the list.
 */
static
VOID
ScRundownNotifyList(
    _In_ PSC_NOTIFY_LIST List,
    _In_ DWORD dwError)
{
    PSC_CLIENT_NOTIFY Notify;

    RtlEnterCriticalSection(&ScNotifyLock);

    while (!IsListEmpty(&List->Requests))
    {
        Notify = CONTAINING_RECORD(List->Requests.Flink, SC_CLIENT_NOTIFY, Entry);

        if (Notify->pBuffer != NULL)
            Notify->pBuffer->dwNotificationStatus = dwError;

        ScDeliverRequest(Notify);
    }

    RemoveEntryList(&List->ListEntry);

    RtlLeaveCriticalSection(&ScNotifyLock);

    LocalFree(List);
}


/**
 * @brief
 * Reads the result queue the manager keeps for this process, for managers reached remotely.
 */
static
DWORD
WINAPI
ScNotifyResultThread(
    _In_ LPVOID Parameter)
{
    PSC_NOTIFY_LIST List = Parameter;
    PSC_RPC_NOTIFY_PARAMS_LIST Results;
    SC_NOTIFY_RPC_HANDLE hQueue;
    DWORD dwError = ERROR_REQUEST_ABORTED;

    RtlEnterCriticalSection(&ScNotifyLock);
    hQueue = List->hQueue;
    RtlLeaveCriticalSection(&ScNotifyLock);

    /* Busy is set during a call, and by a registration that replaces this queue */
    while (InterlockedCompareExchange(&List->Busy, 1, 0) != 1)
    {
        dwError = ScGetNotifyResults(hQueue, &Results);
        InterlockedExchange(&List->Busy, 0);

        if (dwError != ERROR_SUCCESS)
            break;

        ScDispatchResults(Results, List);
        ScCleanupNotifyList(List);
        dwError = ERROR_REQUEST_ABORTED;
    }

    ScRundownNotifyList(List, dwError);
    ScCloseNotifyContext(&hQueue, NULL);
    return 0;
}


/**
 * @brief
 * Finds or makes the list a new request waits in.
 *
 * @param[out] pbShared
 * TRUE when the request joined a remote queue that already has a reader,
 * so its own notify handle is not needed.
 */
static
DWORD
ScGetNotifyList(
    _In_ const GUID *ScmGuid,
    _In_ PSC_CLIENT_NOTIFY Notify,
    _In_ BOOL bCreateQueue,
    _Out_ PSC_NOTIFY_LIST *ppList,
    _Out_ PBOOL pbShared)
{
    PSC_NOTIFY_LIST List;
    PLIST_ENTRY ListEntry;
    HANDLE hThread;
    static const GUID NilGuid = { 0 };
    BOOL bNil = IsEqualGUID(ScmGuid, &NilGuid);

    *ppList = NULL;
    *pbShared = FALSE;

    for (ListEntry = ScNotifyLists.Flink; ListEntry != &ScNotifyLists; ListEntry = ListEntry->Flink)
    {
        List = CONTAINING_RECORD(ListEntry, SC_NOTIFY_LIST, ListEntry);
        if (!IsEqualGUID(&List->ScmGuid, ScmGuid))
            continue;

        if (!bCreateQueue)
        {
            if (!(List->dwFlags & SC_LIST_LOCAL))
                *pbShared = TRUE;

            *ppList = List;
            return ERROR_SUCCESS;
        }

        /* The manager made a new queue, so the old one ran down. Stop its reader. */
        while (InterlockedCompareExchange(&List->Busy, 1, 0) == 1)
            Sleep(250);

        RemoveEntryList(&List->ListEntry);
        InitializeListHead(&List->ListEntry);
        break;
    }

    if (!bCreateQueue && !bNil)
        return ERROR_REQUEST_ABORTED;

    List = LocalAlloc(LPTR, sizeof(*List));
    if (List == NULL)
        return GetLastError();

    List->ScmGuid = *ScmGuid;
    InitializeListHead(&List->Requests);

    if (bNil)
    {
        List->dwFlags |= SC_LIST_LOCAL;
    }
    else
    {
        /* The queue handle belongs to the reader thread from now on */
        List->hQueue = Notify->hNotify;
        Notify->hNotify = NULL;

        hThread = CreateThread(NULL, 0, ScNotifyResultThread, List, 0, &List->dwThreadId);
        if (hThread == NULL)
        {
            Notify->hNotify = List->hQueue;
            LocalFree(List);
            return GetLastError();
        }

        CloseHandle(hThread);
    }

    InsertTailList(&ScNotifyLists, &List->ListEntry);
    *ppList = List;
    return ERROR_SUCCESS;
}


static
DWORD
ScStateEventMask(
    _In_ DWORD dwState)
{
    if (dwState == 0 || dwState > SERVICE_PAUSED)
        return 0;

    return 1UL << (dwState - 1);
}


/**
 * @brief
 * Asks the manager for the WNF state name that carries the status events of a service.
 */
static
DWORD
ScQueryStatusStateName(
    _In_ SC_HANDLE hService,
    _Out_ PWNF_STATE_NAME StateName)
{
    SC_RPC_CONFIG_STATE_INFO Info;
    DWORD dwError;

    RtlZeroMemory(&Info, sizeof(Info));

    RpcTryExcept
    {
        dwError = RI_ScQueryServiceConfig((SC_RPC_HANDLE)hService, SC_STATE_NAME_STATUS, &Info);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = ScmRpcStatusToWinError(RpcExceptionCode());
    }
    RpcEndExcept;

    if (dwError == ERROR_SUCCESS && Info.pStateName == NULL)
        dwError = ERROR_INVALID_DATA;

    if (dwError == ERROR_SUCCESS)
        RtlCopyMemory(StateName, Info.pStateName, sizeof(*StateName));

    if (Info.pStateName != NULL)
        midl_user_free(Info.pStateName);

    return dwError;
}


/**
 * @brief
 * APC that hands a WNF result to the thread that asked for it.
 */
static
VOID
NTAPI
ScLightNotifyApc(
    _In_ PVOID NormalContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PSC_LIGHT_NOTIFY Light = NormalContext;
    PSERVICE_NOTIFY_2W pBuffer;

    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    RtlEnterCriticalSection(&ScNotifyLock);

    CloseHandle(Light->hThread);
    Light->hThread = NULL;

    pBuffer = Light->pBuffer;
    if (pBuffer != NULL)
    {
        pBuffer->ServiceStatus = Light->Status;
        pBuffer->dwNotificationStatus = Light->dwError;
        pBuffer->dwNotificationTriggered = Light->dwTriggered;

        Light->bInCallback = TRUE;
        RtlLeaveCriticalSection(&ScNotifyLock);

        pBuffer->pfnNotifyCallback(pBuffer);

        RtlEnterCriticalSection(&ScNotifyLock);
        Light->bInCallback = FALSE;
    }

    Light->bApcQueued = FALSE;
    if (Light->bFreeLater)
        LocalFree(Light);

    RtlLeaveCriticalSection(&ScNotifyLock);
}


/**
 * @brief
 * WNF callback for the status state name of a service.
 *
 * The data is the event mask the manager posted. A change stamp of 0 means the
 * name was deleted along with the service. The current status is read back and
 * the request fires once, through an APC.
 */
static
NTSTATUS
NTAPI
ScLightNotifyCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    PSC_LIGHT_NOTIFY Light = CallbackContext;
    DWORD dwEvent = 0;
    DWORD cbNeeded;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(TypeId);

    if (ChangeStamp == 0)
        dwEvent = SERVICE_NOTIFY_DELETED;
    else if (Buffer != NULL && Length >= sizeof(dwEvent))
        dwEvent = *(const DWORD *)Buffer;

    RtlEnterCriticalSection(&ScNotifyLock);

    if (dwEvent == SERVICE_NOTIFY_DELETED || dwEvent == SERVICE_NOTIFY_DELETE_PENDING)
        Light->bDeleted = TRUE;

    if (Light->Subscription == NULL || (ChangeStamp != 0 && ChangeStamp == Light->ChangeStamp))
        goto done;

    Light->ChangeStamp = ChangeStamp;

    if (!(dwEvent & Light->dwNotifyMask))
        goto done;

    if (!QueryServiceStatusEx(Light->hService,
                              SC_STATUS_PROCESS_INFO,
                              (LPBYTE)&Light->Status,
                              sizeof(Light->Status),
                              &cbNeeded))
    {
        Light->dwError = GetLastError();
    }
    else
    {
        /* Report the state the service is in now, unless it is going away */
        if (!Light->bDeleted)
        {
            dwEvent = ScStateEventMask(Light->Status.dwCurrentState);
            if (!(dwEvent & Light->dwNotifyMask))
                goto done;
        }

        Light->dwTriggered = dwEvent;
        Light->dwError = ERROR_SUCCESS;
    }

    RtlUnsubscribeWnfStateChangeNotification(Light->Subscription);
    Light->Subscription = NULL;

    Status = NtQueueApcThread(Light->hThread, ScLightNotifyApc, Light, NULL, NULL);
    if (NT_SUCCESS(Status))
    {
        Light->bApcQueued = TRUE;
    }
    else
    {
        CloseHandle(Light->hThread);
        Light->hThread = NULL;
    }

done:
    RtlLeaveCriticalSection(&ScNotifyLock);
    return STATUS_SUCCESS;
}


/**
 * @brief
 * Registers a local status request on the WNF state name of the service.
 *
 * A request made again by the same thread on the same handle and buffer reuses
 * the old one and only hears about changes after the last one it saw.
 */
static
DWORD
ScRequestLightNotify(
    _In_ SC_HANDLE hService,
    _In_ DWORD dwNotifyMask,
    _In_ PSERVICE_NOTIFY_2W pBuffer)
{
    PSC_LIGHT_NOTIFY NewLight;
    PSC_LIGHT_NOTIFY Light;
    PSC_LIGHT_NOTIFY Old;
    PLIST_ENTRY ListEntry;
    WNF_STATE_NAME StateName;
    HANDLE hThread;
    NTSTATUS Status;
    DWORD dwError;

    NewLight = LocalAlloc(LPTR, sizeof(*NewLight));
    if (NewLight == NULL)
        return GetLastError();

    NewLight->Tag = SC_LIGHT_NOTIFY_TAG;
    NewLight->hService = hService;
    NewLight->dwThreadId = GetCurrentThreadId();
    InitializeListHead(&NewLight->Entry);

    hThread = OpenThread(THREAD_SET_CONTEXT | SYNCHRONIZE, FALSE, NewLight->dwThreadId);
    if (hThread == NULL)
    {
        dwError = GetLastError();
        LocalFree(NewLight);
        return dwError;
    }

    Light = NewLight;

    RtlEnterCriticalSection(&ScNotifyLock);

    for (ListEntry = ScLightRequests.Flink; ListEntry != &ScLightRequests; ListEntry = ListEntry->Flink)
    {
        Old = CONTAINING_RECORD(ListEntry, SC_LIGHT_NOTIFY, Entry);
        if (Old->hService == hService &&
            Old->dwThreadId == NewLight->dwThreadId &&
            Old->pBuffer == pBuffer &&
            Old->Subscription == NULL)
        {
            Light = Old;
            break;
        }
    }

    if (Light != NewLight)
    {
        if (Light->bDeleted)
        {
            dwError = ERROR_SERVICE_MARKED_FOR_DELETE;
            goto done;
        }

        /* Other events wanted: start over from the current state */
        if (Light->dwNotifyMask != dwNotifyMask)
            Light->ChangeStamp = 0;
    }

    dwError = ScQueryStatusStateName(hService, &StateName);
    if (dwError != ERROR_SUCCESS)
        goto done;

    Status = RtlSubscribeWnfStateChangeNotification(&Light->Subscription,
                                                    StateName,
                                                    Light->ChangeStamp,
                                                    ScLightNotifyCallback,
                                                    Light,
                                                    NULL,
                                                    0);
    if (!NT_SUCCESS(Status))
    {
        Light->Subscription = NULL;
        dwError = RtlNtStatusToDosError(Status);
        goto done;
    }

    Light->hThread = hThread;
    hThread = NULL;
    Light->dwNotifyMask = dwNotifyMask;
    Light->pBuffer = pBuffer;

    if (Light == NewLight)
    {
        InsertTailList(&ScLightRequests, &NewLight->Entry);
        NewLight = NULL;
    }

done:
    RtlLeaveCriticalSection(&ScNotifyLock);

    if (NewLight != NULL)
        LocalFree(NewLight);

    if (hThread != NULL)
        CloseHandle(hThread);

    return dwError;
}


/**
 * @brief
 * Ends the WNF requests made on a handle that is being closed.
 */
static
VOID
ScCloseLightRequests(
    _In_ SC_HANDLE hService)
{
    PSC_LIGHT_NOTIFY Light;
    PLIST_ENTRY ListEntry;
    PVOID Subscription;

    RtlEnterCriticalSection(&ScNotifyLock);

    ListEntry = ScLightRequests.Flink;
    while (ListEntry != &ScLightRequests)
    {
        Light = CONTAINING_RECORD(ListEntry, SC_LIGHT_NOTIFY, Entry);
        if (Light->hService != hService)
        {
            ListEntry = ListEntry->Flink;
            continue;
        }

        Light->pBuffer = NULL;

        /* A queued APC must run first, unless its thread is gone */
        if (Light->bApcQueued &&
            !Light->bInCallback &&
            WaitForSingleObjectEx(Light->hThread, 0, FALSE) != WAIT_OBJECT_0)
        {
            RtlLeaveCriticalSection(&ScNotifyLock);
            SleepEx(250, TRUE);
            RtlEnterCriticalSection(&ScNotifyLock);
            ListEntry = ScLightRequests.Flink;
            continue;
        }

        RemoveEntryList(&Light->Entry);
        InitializeListHead(&Light->Entry);

        Subscription = Light->Subscription;
        Light->Subscription = NULL;

        if (Subscription != NULL)
        {
            RtlLeaveCriticalSection(&ScNotifyLock);
            RtlUnsubscribeWnfNotificationWaitForCompletion(Subscription);
            RtlEnterCriticalSection(&ScNotifyLock);
        }

        if (Light->hThread != NULL)
        {
            CloseHandle(Light->hThread);
            Light->hThread = NULL;
        }

        if (Light->bInCallback)
            Light->bFreeLater = TRUE;
        else
            LocalFree(Light);

        ListEntry = ScLightRequests.Flink;
    }

    RtlLeaveCriticalSection(&ScNotifyLock);
}


/**
 * @brief
 * Registers a status change notification. Shared by the ANSI and Unicode exports.
 */
static
DWORD
ScRequestStatusNotify(
    _In_ SC_HANDLE hService,
    _In_ BOOL bAnsi,
    _In_ DWORD dwNotifyMask,
    _In_ PSERVICE_NOTIFY_2W pBuffer)
{
    SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    SC_RPC_NOTIFY_PARAMS NotifyParams;
    PSC_CLIENT_NOTIFY Notify = NULL;
    PSC_NOTIFY_LIST List = NULL;
    FILETIME CreationTime;
    FILETIME Unused;
    GUID ClientId;
    GUID ScmGuid;
    HMODULE hModule = NULL;
    PVOID Routine = ScNotifyApcRoutine;
    BOOL bCreateQueue = FALSE;
    BOOL bApcFired = TRUE;
    BOOL bShared = FALSE;
    BOOL bLrpc = FALSE;
    DWORD dwError;

    if (hService == NULL ||
        (dwNotifyMask & SC_NOTIFY_ALL_EVENTS) == 0 ||
        ((dwNotifyMask & SC_NOTIFY_CREATE_DELETE) && (dwNotifyMask & SC_NOTIFY_SERVICE_EVENTS)) ||
        pBuffer == NULL ||
        (pBuffer->dwVersion != SERVICE_NOTIFY_STATUS_CHANGE_1 &&
         pBuffer->dwVersion != SERVICE_NOTIFY_STATUS_CHANGE_2) ||
        (pBuffer->dwVersion < SERVICE_NOTIFY_STATUS_CHANGE_2 && (dwNotifyMask & SC_NOTIFY_CREATE_DELETE)) ||
        pBuffer->pfnNotifyCallback == NULL)
    {
        return ERROR_INVALID_PARAMETER;
    }

    /* Keep the callback loaded while the request is out */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCWSTR)pBuffer->pfnNotifyCallback,
                            &hModule))
    {
        dwError = GetLastError();
        if (dwError != ERROR_MOD_NOT_FOUND)
            return dwError;
        hModule = NULL;
    }

    pBuffer->dwNotificationStatus = ERROR_SUCCESS;
    RtlZeroMemory(&pBuffer->ServiceStatus, sizeof(pBuffer->ServiceStatus));

    dwError = ScIsLrpcHandle(hService, &bLrpc);
    if (dwError != ERROR_SUCCESS)
        goto done;

    /* Local requests for service events only go through WNF */
    if (bLrpc && !(dwNotifyMask & ~SC_NOTIFY_SERVICE_EVENTS))
    {
        dwError = ScRequestLightNotify(hService, dwNotifyMask, pBuffer);
        goto done;
    }

    dwError = ScInitializeNotify();
    if (dwError != ERROR_SUCCESS)
        goto done;

    /* A local client names itself by its creation time, a remote one by a GUID */
    RtlZeroMemory(&ClientId, sizeof(ClientId));
    if (bLrpc)
    {
        if (!GetProcessTimes(GetCurrentProcess(), &CreationTime, &Unused, &Unused, &Unused))
        {
            dwError = GetLastError();
            goto done;
        }

        RtlCopyMemory(&ClientId, &CreationTime, sizeof(CreationTime));
    }
    else
    {
        ClientId = ScClientProcessGuid;
    }

    Notify = LocalAlloc(LPTR, sizeof(*Notify));
    if (Notify == NULL)
    {
        dwError = GetLastError();
        goto done;
    }

    Notify->Tag = SC_NOTIFY_TAG;
    if (bAnsi)
        Notify->dwFlags |= SC_NOTIFY_ANSI;
    if (hModule == NULL)
        Notify->dwFlags |= SC_NOTIFY_NO_MODULE;
    InitializeListHead(&Notify->Entry);

    Notify->hThread = OpenThread(THREAD_SET_CONTEXT, FALSE, GetCurrentThreadId());
    if (Notify->hThread == NULL)
    {
        dwError = GetLastError();
        goto done;
    }

    RtlZeroMemory(&Params, sizeof(Params));
    Params.ullThreadId = GetCurrentThreadId();
    Params.dwNotifyMask = dwNotifyMask;
    RtlCopyMemory(Params.CallbackAddressArray, &Routine, sizeof(Routine));
    RtlCopyMemory(Params.CallbackParamAddressArray, &Notify, sizeof(Notify));

    NotifyParams.dwInfoLevel = pBuffer->dwVersion;
    NotifyParams.pStatusChangeParam2 = &Params;

    RtlEnterCriticalSection(&ScNotifyLock);

    Notify->dwSequence = ScNotifySequence++;
    Params.dwSequence = Notify->dwSequence;

    Notify->dwFlags |= SC_NOTIFY_IN_RPC;

    RpcTryExcept
    {
        dwError = RNotifyServiceStatusChange((SC_RPC_HANDLE)hService,
                                             NotifyParams,
                                             &ClientId,
                                             &ScmGuid,
                                             &bCreateQueue,
                                             &Notify->hNotify);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = ScmRpcStatusToWinError(RpcExceptionCode());
    }
    RpcEndExcept;

    Notify->dwFlags &= ~SC_NOTIFY_IN_RPC;

    if (dwError == ERROR_SUCCESS)
    {
        dwError = ScGetNotifyList(&ScmGuid, Notify, bCreateQueue, &List, &bShared);
        if (dwError == ERROR_SUCCESS)
        {
            InsertTailList(&List->Requests, &Notify->Entry);
            Notify->List = List;
            Notify->hService = hService;
            Notify->pBuffer = pBuffer;
        }
    }

    if (dwError != ERROR_SUCCESS || bShared)
    {
        if (Notify->hNotify != NULL)
        {
            Notify->dwFlags |= SC_NOTIFY_IN_RPC;
            ScCloseNotifyContext(&Notify->hNotify, &bApcFired);
            Notify->dwFlags &= ~SC_NOTIFY_IN_RPC;
        }
        else
        {
            bApcFired = (Notify->dwFlags & SC_NOTIFY_FIRE_LATER) != 0;
        }

        /* A queued APC frees the request itself */
        if (dwError != ERROR_SUCCESS && !bApcFired)
        {
            RtlLeaveCriticalSection(&ScNotifyLock);
            goto done;
        }
    }

    if (Notify->dwFlags & SC_NOTIFY_FIRE_LATER)
        ScNotifyApcRoutine(Notify, NULL, NULL);

    Notify = NULL;

    RtlLeaveCriticalSection(&ScNotifyLock);

done:
    if (Notify != NULL)
    {
        if (Notify->hThread != NULL)
            CloseHandle(Notify->hThread);
        LocalFree(Notify);
    }

    if (hModule != NULL)
        FreeLibrary(hModule);

    return dwError;
}


/**********************************************************************
 *  NotifyServiceStatusChangeA
 *
 * @implemented
 */
DWORD
WINAPI
NotifyServiceStatusChangeA(
    _In_ SC_HANDLE hService,
    _In_ DWORD dwNotifyMask,
    _In_ PSERVICE_NOTIFYA pNotifyBuffer)
{
    TRACE("NotifyServiceStatusChangeA(%p 0x%lx %p)\n", hService, dwNotifyMask, pNotifyBuffer);

    return ScRequestStatusNotify(hService, TRUE, dwNotifyMask, (PSERVICE_NOTIFY_2W)pNotifyBuffer);
}


/**********************************************************************
 *  NotifyServiceStatusChangeW
 *
 * @implemented
 */
DWORD
WINAPI
NotifyServiceStatusChangeW(
    _In_ SC_HANDLE hService,
    _In_ DWORD dwNotifyMask,
    _In_ PSERVICE_NOTIFYW pNotifyBuffer)
{
    TRACE("NotifyServiceStatusChangeW(%p 0x%lx %p)\n", hService, dwNotifyMask, pNotifyBuffer);

    return ScRequestStatusNotify(hService, FALSE, dwNotifyMask, pNotifyBuffer);
}


static
BOOL
ScIsCallbackPending(
    _In_ SC_HANDLE hService)
{
    PSC_PENDING_CALLBACK Pending;
    PLIST_ENTRY ListEntry;

    for (ListEntry = ScPendingCallbacks.Flink; ListEntry != &ScPendingCallbacks; ListEntry = ListEntry->Flink)
    {
        Pending = CONTAINING_RECORD(ListEntry, SC_PENDING_CALLBACK, Entry);
        if (Pending->hService == hService && Pending->dwThreadId != GetCurrentThreadId())
            return TRUE;
    }

    return FALSE;
}


static
PSC_CLIENT_NOTIFY
ScFindRequest(
    _In_ PLIST_ENTRY Head,
    _In_ SC_HANDLE hService)
{
    PSC_CLIENT_NOTIFY Notify;
    PLIST_ENTRY ListEntry;

    for (ListEntry = Head->Flink; ListEntry != Head; ListEntry = ListEntry->Flink)
    {
        Notify = CONTAINING_RECORD(ListEntry, SC_CLIENT_NOTIFY, Entry);
        if (Notify->hService == hService)
            return Notify;
    }

    return NULL;
}


/**
 * @brief
 * Closes a service or manager handle that has a notification out.
 *
 * @param[out] pbClosed
 * TRUE when this function already sent RCloseServiceHandle.
 */
DWORD
ScCloseNotifyServiceHandle(
    _Inout_ SC_HANDLE *phService,
    _Out_ PBOOL pbClosed)
{
    PSC_CLIENT_NOTIFY Notify = NULL;
    PSC_NOTIFY_LIST List;
    PLIST_ENTRY ListEntry;
    SC_HANDLE hService = *phService;
    HANDLE hReaderThread = NULL;
    BOOL bFlushApc = FALSE;
    BOOL bQueueGone = FALSE;
    BOOL bBlockGone = FALSE;
    BOOL bApcFired;
    DWORD dwError;

    *pbClosed = FALSE;

    ScCloseLightRequests(hService);

    if (!ScNotifyInitialized)
        return ERROR_SUCCESS;

    RtlEnterCriticalSection(&ScNotifyLock);

    /* A callback on another thread may still use the handle */
    while (ScIsCallbackPending(hService))
    {
        RtlLeaveCriticalSection(&ScNotifyLock);
        Sleep(250);
        RtlEnterCriticalSection(&ScNotifyLock);
    }

    Notify = ScFindRequest(&ScDeliveredRequests, hService);
    if (Notify != NULL)
    {
        bFlushApc = TRUE;
    }
    else
    {
        for (ListEntry = ScNotifyLists.Flink; ListEntry != &ScNotifyLists && Notify == NULL; ListEntry = ListEntry->Flink)
        {
            List = CONTAINING_RECORD(ListEntry, SC_NOTIFY_LIST, ListEntry);
            Notify = ScFindRequest(&List->Requests, hService);
        }
    }

    if (Notify == NULL)
    {
        RtlLeaveCriticalSection(&ScNotifyLock);
        return ERROR_SUCCESS;
    }

    *pbClosed = TRUE;

    Notify->dwFlags |= SC_NOTIFY_IN_RPC;

    RpcTryExcept
    {
        dwError = RCloseServiceHandle((LPSC_RPC_HANDLE)phService);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = ScmRpcStatusToWinError(RpcExceptionCode());
    }
    RpcEndExcept;

    /* Nobody gets the callback anymore */
    Notify->pBuffer = NULL;
    Notify->hService = NULL;

    if (dwError == SCM_CLOSE_NOTIFY_QUEUE_GONE)
    {
        bQueueGone = TRUE;
        dwError = ERROR_SUCCESS;
    }
    else if (dwError == SCM_CLOSE_NOTIFY_BLOCK_GONE)
    {
        bBlockGone = TRUE;
        dwError = ERROR_SUCCESS;
    }

    Notify->dwFlags &= ~SC_NOTIFY_IN_RPC;

    if (dwError == ERROR_SUCCESS && Notify->List != &ScDeliveredList)
    {
        if (!(Notify->List->dwFlags & SC_LIST_LOCAL))
        {
            if (bQueueGone)
            {
                hReaderThread = OpenThread(SYNCHRONIZE | THREAD_QUERY_INFORMATION, FALSE, Notify->List->dwThreadId);
            }
            else if (bBlockGone && Notify->hNotify == NULL)
            {
                ScFreeRequest(Notify);
                Notify = NULL;
            }
        }
        else
        {
            Notify->dwFlags |= SC_NOTIFY_IN_RPC;
            ScCloseNotifyContext(&Notify->hNotify, &bApcFired);
            Notify->dwFlags &= ~SC_NOTIFY_IN_RPC;

            if (bApcFired)
            {
                bFlushApc = TRUE;
            }
            else
            {
                ScFreeRequest(Notify);
                Notify = NULL;
            }
        }
    }

    if (Notify != NULL && (Notify->dwFlags & SC_NOTIFY_FIRE_LATER))
        ScNotifyApcRoutine(Notify, NULL, NULL);

    RtlLeaveCriticalSection(&ScNotifyLock);

    /* Let an APC queued to this thread free its request */
    if (dwError == ERROR_SUCCESS && bFlushApc)
        SleepEx(0, TRUE);

    if (hReaderThread != NULL)
    {
        WaitForSingleObject(hReaderThread, SC_QUEUE_THREAD_WAIT_MS);
        CloseHandle(hReaderThread);
    }

    return dwError;
}

/* EOF */
