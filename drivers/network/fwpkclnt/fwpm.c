/*
 * PROJECT:     ReactOS Filter Engine Client
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Filter engine sessions, transactions and the management store
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The base filtering engine lives in this driver instead of a service. It
 * keeps providers, sublayers, callouts, filters and provider contexts with
 * their keys and identifiers, runs transactions and tells callouts about
 * filters that name them. The TCP/IP stack does not classify traffic, so the
 * filters never match anything.
 */

#include "fwpkp.h"

#define NDEBUG
#include <debug.h>

#define FWPK_FIRST_RUNTIME_ID       0x10000
#define FWPK_AUTHN_WINNT            10
#define FWPK_AUTHN_DEFAULT          0xFFFFFFFF

typedef struct _FWPK_BFE_SUBSCRIPTION
{
    LIST_ENTRY Link;
    FWPM_SERVICE_STATE_CHANGE_CALLBACK0 Callback;
    PVOID Context;
} FWPK_BFE_SUBSCRIPTION, *PFWPK_BFE_SUBSCRIPTION;

ERESOURCE FwpkLock;
static LIST_ENTRY FwpkEngines;
static LIST_ENTRY FwpkObjects;
static LIST_ENTRY FwpkBfeSubscriptions;
static UINT64 FwpkNextId = FWPK_FIRST_RUNTIME_ID;
static BOOLEAN FwpkInitialized;

VOID
FwpkAcquire(VOID)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&FwpkLock, TRUE);
}

VOID
FwpkRelease(VOID)
{
    ExReleaseResourceLite(&FwpkLock);
    KeLeaveCriticalRegion();
}

/* Caller holds the lock */
PFWPK_ENGINE
FwpkLookupEngine(
    _In_opt_ HANDLE EngineHandle)
{
    PLIST_ENTRY Link;

    for (Link = FwpkEngines.Flink; Link != &FwpkEngines; Link = Link->Flink)
    {
        if ((HANDLE)CONTAINING_RECORD(Link, FWPK_ENGINE, Link) == EngineHandle)
            return CONTAINING_RECORD(Link, FWPK_ENGINE, Link);
    }

    return NULL;
}

/* Caller holds the lock. Objects deleted in an open transaction are gone already */
PFWPK_OBJECT
FwpkFindByKey(
    _In_ FWPK_OBJECT_TYPE Type,
    _In_ const GUID *Key)
{
    PFWPK_OBJECT Object;
    PLIST_ENTRY Link;

    for (Link = FwpkObjects.Flink; Link != &FwpkObjects; Link = Link->Flink)
    {
        Object = CONTAINING_RECORD(Link, FWPK_OBJECT, Link);
        if (Object->Type == Type && !Object->DeletedIn && IsEqualGUID(&Object->Key, Key))
            return Object;
    }

    return NULL;
}

static
PFWPK_OBJECT
FwpkFindById(
    _In_ FWPK_OBJECT_TYPE Type,
    _In_ UINT64 Id)
{
    PFWPK_OBJECT Object;
    PLIST_ENTRY Link;

    for (Link = FwpkObjects.Flink; Link != &FwpkObjects; Link = Link->Flink)
    {
        Object = CONTAINING_RECORD(Link, FWPK_OBJECT, Link);
        if (Object->Type == Type && !Object->DeletedIn && Object->Id == Id)
            return Object;
    }

    return NULL;
}

/**
 * @brief Allocates memory handed to the caller, which gives it back with FwpmFreeMemory0.
 */
PVOID
FwpkAllocateReturned(
    _In_ SIZE_T Size)
{
    return ExAllocatePoolZero(NonPagedPoolNx, Size, TAG_FWPK_ENUM);
}

/* Caller holds the lock. A callout registering late hears about the filters that name it */
VOID
FwpkAnnounceFilters(
    _In_ const GUID *CalloutKey)
{
    PFWPK_OBJECT Object;
    PLIST_ENTRY Link;

    for (Link = FwpkObjects.Flink; Link != &FwpkObjects; Link = Link->Flink)
    {
        Object = CONTAINING_RECORD(Link, FWPK_OBJECT, Link);
        if (Object->Type == FwpkFilter && !Object->DeletedIn && IsEqualGUID(&Object->Callout, CalloutKey))
            FwpkNotifyCallout(Object, FWPS_CALLOUT_NOTIFY_ADD_FILTER);
    }
}

static
BOOLEAN
FwpkIsNullGuid(
    _In_ const GUID *Guid)
{
    static const GUID NullGuid = { 0 };

    return IsEqualGUID(Guid, &NullGuid);
}

static
NTSTATUS
FwpkCreateObject(
    _In_ PFWPK_ENGINE Engine,
    _In_ FWPK_OBJECT_TYPE Type,
    _In_ const GUID *Key,
    _Out_ PFWPK_OBJECT *Result)
{
    PFWPK_OBJECT Object;
    NTSTATUS Status;

    Object = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Object), TAG_FWPK);
    if (!Object)
        return STATUS_NO_MEMORY;

    Object->Type = Type;
    Object->Key = *Key;

    /* A zero key asks the engine to pick one */
    if (FwpkIsNullGuid(Key))
    {
        Status = ExUuidCreate(&Object->Key);
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Object, TAG_FWPK);
            return Status;
        }
    }
    else if (FwpkFindByKey(Type, Key))
    {
        ExFreePoolWithTag(Object, TAG_FWPK);
        return STATUS_FWP_ALREADY_EXISTS;
    }

    if (Engine->Dynamic)
        Object->Owner = Engine;
    if (Engine->InTransaction)
        Object->AddedIn = Engine;

    *Result = Object;
    return STATUS_SUCCESS;
}

static
VOID
FwpkInsertObject(
    _In_ PFWPK_OBJECT Object)
{
    InsertTailList(&FwpkObjects, &Object->Link);
}

/* Caller holds the lock */
static
VOID
FwpkDestroyObject(
    _In_ PFWPK_OBJECT Object)
{
    if (Object->Type == FwpkFilter)
        FwpkNotifyCallout(Object, FWPS_CALLOUT_NOTIFY_DELETE_FILTER);
    else if (Object->Type == FwpkCallout)
        FwpkReleaseCalloutKey(&Object->Key);

    RemoveEntryList(&Object->Link);
    ExFreePoolWithTag(Object, TAG_FWPK);
}

static
NTSTATUS
FwpkCheckProvider(
    _In_opt_ const GUID *ProviderKey)
{
    if (ProviderKey && !FwpkFindByKey(FwpkProvider, ProviderKey))
        return STATUS_FWP_PROVIDER_NOT_FOUND;

    return STATUS_SUCCESS;
}

/* Caller holds the lock. Ends an open transaction one way or the other */
static
VOID
FwpkFinishTransaction(
    _In_ PFWPK_ENGINE Engine,
    _In_ BOOLEAN Commit)
{
    PFWPK_OBJECT Object;
    PLIST_ENTRY Link, Next;

    /* Filters go before what they reference, so walk from the newest */
    for (Link = FwpkObjects.Blink; Link != &FwpkObjects; Link = Next)
    {
        Next = Link->Blink;
        Object = CONTAINING_RECORD(Link, FWPK_OBJECT, Link);

        if (Object->AddedIn == Engine)
        {
            Object->AddedIn = NULL;
            if (!Commit)
            {
                FwpkDestroyObject(Object);
                continue;
            }
        }

        if (Object->DeletedIn == Engine)
        {
            Object->DeletedIn = NULL;
            if (Commit)
                FwpkDestroyObject(Object);
        }
    }

    Engine->InTransaction = FALSE;
}

/**
 * @brief Opens a session to the filter engine.
 *
 * @param[in] serverName
 * Must be NULL, the engine is local.
 *
 * @param[in] authnService
 * RPC_C_AUTHN_WINNT or RPC_C_AUTHN_DEFAULT.
 */
NTSTATUS
NTAPI
FwpmEngineOpen0(
    _In_opt_ const wchar_t *serverName,
    _In_ UINT32 authnService,
    _In_opt_ struct _SEC_WINNT_AUTH_IDENTITY_W *authIdentity,
    _In_opt_ const FWPM_SESSION0 *session,
    _Out_ HANDLE *engineHandle)
{
    PFWPK_ENGINE Engine;

    UNREFERENCED_PARAMETER(authIdentity);

    if (!engineHandle)
        return STATUS_FWP_NULL_POINTER;

    *engineHandle = NULL;

    if (serverName || (authnService != FWPK_AUTHN_WINNT && authnService != FWPK_AUTHN_DEFAULT))
        return STATUS_FWP_INVALID_PARAMETER;

    Engine = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Engine), TAG_FWPK);
    if (!Engine)
        return STATUS_NO_MEMORY;

    Engine->Dynamic = session && (session->flags & FWPM_SESSION_FLAG_DYNAMIC);
    InitializeListHead(&Engine->Enums);

    FwpkAcquire();
    InsertTailList(&FwpkEngines, &Engine->Link);
    FwpkRelease();

    *engineHandle = (HANDLE)Engine;
    return STATUS_SUCCESS;
}

/**
 * @brief Closes a session. An open transaction is aborted and the objects of a dynamic session go away.
 */
NTSTATUS
NTAPI
FwpmEngineClose0(
    _Inout_ HANDLE engineHandle)
{
    PFWPK_ENGINE Engine;
    PFWPK_OBJECT Object;
    PLIST_ENTRY Link, Next;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        FwpkRelease();
        return STATUS_INVALID_HANDLE;
    }

    if (Engine->InTransaction)
        FwpkFinishTransaction(Engine, FALSE);

    for (Link = FwpkObjects.Blink; Link != &FwpkObjects; Link = Next)
    {
        Next = Link->Blink;
        Object = CONTAINING_RECORD(Link, FWPK_OBJECT, Link);
        if (Object->Owner == Engine)
            FwpkDestroyObject(Object);
    }

    FwpkIpsecEngineClosed(Engine);
    RemoveEntryList(&Engine->Link);

    FwpkRelease();

    ExFreePoolWithTag(Engine, TAG_FWPK);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
FwpmTransactionBegin0(
    _In_ HANDLE engineHandle,
    _In_ UINT32 flags)
{
    PFWPK_ENGINE Engine;
    NTSTATUS Status = STATUS_SUCCESS;

    if (flags & ~FWPM_TXN_READ_ONLY)
        return STATUS_FWP_INVALID_FLAGS;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
        Status = STATUS_INVALID_HANDLE;
    else if (Engine->InTransaction)
        Status = STATUS_FWP_TXN_IN_PROGRESS;
    else
        Engine->InTransaction = TRUE;

    FwpkRelease();
    return Status;
}

static
NTSTATUS
FwpkEndTransaction(
    _In_ HANDLE EngineHandle,
    _In_ BOOLEAN Commit)
{
    PFWPK_ENGINE Engine;
    NTSTATUS Status = STATUS_SUCCESS;

    FwpkAcquire();

    Engine = FwpkLookupEngine(EngineHandle);
    if (!Engine)
        Status = STATUS_INVALID_HANDLE;
    else if (!Engine->InTransaction)
        Status = STATUS_FWP_NO_TXN_IN_PROGRESS;
    else
        FwpkFinishTransaction(Engine, Commit);

    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
FwpmTransactionCommit0(
    _In_ HANDLE engineHandle)
{
    return FwpkEndTransaction(engineHandle, TRUE);
}

NTSTATUS
NTAPI
FwpmTransactionAbort0(
    _In_ HANDLE engineHandle)
{
    return FwpkEndTransaction(engineHandle, FALSE);
}

VOID
NTAPI
FwpmFreeMemory0(
    _Inout_ PVOID *p)
{
    if (!p)
        return;

    if (*p)
        ExFreePoolWithTag(*p, TAG_FWPK_ENUM);
    *p = NULL;
}

/**
 * @remarks Security descriptors are not kept, every caller of this engine runs in kernel mode.
 */
NTSTATUS
NTAPI
FwpmProviderAdd0(
    _In_ HANDLE engineHandle,
    _In_ const FWPM_PROVIDER0 *provider,
    _In_opt_ PSECURITY_DESCRIPTOR sd)
{
    PFWPK_ENGINE Engine;
    PFWPK_OBJECT Object;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(sd);

    if (!provider)
        return STATUS_FWP_NULL_POINTER;

    if (!provider->displayData.name)
        return STATUS_FWP_NULL_DISPLAY_NAME;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Status = FwpkCreateObject(Engine, FwpkProvider, &provider->providerKey, &Object);
    if (NT_SUCCESS(Status))
        FwpkInsertObject(Object);

Quit:
    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
FwpmSubLayerAdd0(
    _In_ HANDLE engineHandle,
    _In_ const FWPM_SUBLAYER0 *subLayer,
    _In_opt_ PSECURITY_DESCRIPTOR sd)
{
    PFWPK_ENGINE Engine;
    PFWPK_OBJECT Object;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(sd);

    if (!subLayer)
        return STATUS_FWP_NULL_POINTER;

    if (!subLayer->displayData.name)
        return STATUS_FWP_NULL_DISPLAY_NAME;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Status = FwpkCheckProvider(subLayer->providerKey);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (IsEqualGUID(&subLayer->subLayerKey, &FWPM_SUBLAYER_UNIVERSAL))
    {
        Status = STATUS_FWP_ALREADY_EXISTS;
        goto Quit;
    }

    Status = FwpkCreateObject(Engine, FwpkSubLayer, &subLayer->subLayerKey, &Object);
    if (NT_SUCCESS(Status))
    {
        Object->Weight = subLayer->weight;
        FwpkInsertObject(Object);
    }

Quit:
    FwpkRelease();
    return Status;
}

/**
 * @brief Adds a callout to the store. It shares the runtime identifier of a registered callout with the same key.
 */
NTSTATUS
NTAPI
FwpmCalloutAdd0(
    _In_ HANDLE engineHandle,
    _In_ const FWPM_CALLOUT0 *callout,
    _In_opt_ PSECURITY_DESCRIPTOR sd,
    _Out_opt_ UINT32 *id)
{
    PFWPK_ENGINE Engine;
    PFWPK_OBJECT Object;
    UINT32 CalloutId;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(sd);

    if (!callout)
        return STATUS_FWP_NULL_POINTER;

    if (!callout->displayData.name)
        return STATUS_FWP_NULL_DISPLAY_NAME;

    if (FwpkIsNullGuid(&callout->applicableLayer))
        return STATUS_FWP_LAYER_NOT_FOUND;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Status = FwpkCheckProvider(callout->providerKey);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = FwpkCreateObject(Engine, FwpkCallout, &callout->calloutKey, &Object);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = FwpkCalloutIdForKey(&Object->Key, &CalloutId);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Object, TAG_FWPK);
        goto Quit;
    }

    Object->Id = CalloutId;
    Object->Layer = callout->applicableLayer;
    FwpkInsertObject(Object);

    if (id)
        *id = CalloutId;

Quit:
    FwpkRelease();
    return Status;
}

static
NTSTATUS
FwpkReadWeight(
    _In_ const FWP_VALUE0 *Weight,
    _Out_ PUINT64 Value)
{
    switch (Weight->type)
    {
        case FWP_EMPTY:
            *Value = 0;
            return STATUS_SUCCESS;

        /* A small weight picks one of the sixteen ranges, the engine sets the rest */
        case FWP_UINT8:
            if (Weight->uint8 > 15)
                return STATUS_FWP_INVALID_WEIGHT;
            *Value = (UINT64)Weight->uint8 << 60;
            return STATUS_SUCCESS;

        case FWP_UINT64:
            if (!Weight->uint64)
                return STATUS_FWP_NULL_POINTER;
            *Value = *Weight->uint64;
            return STATUS_SUCCESS;

        default:
            return STATUS_FWP_INVALID_WEIGHT;
    }
}

/**
 * @brief Adds a filter. A filter whose action is a callout is announced to that callout.
 * @remarks The filter conditions are checked for presence only, the stack never evaluates them.
 */
NTSTATUS
NTAPI
FwpmFilterAdd0(
    _In_ HANDLE engineHandle,
    _In_ const FWPM_FILTER0 *filter,
    _In_opt_ PSECURITY_DESCRIPTOR sd,
    _Out_opt_ UINT64 *id)
{
    PFWPK_OBJECT Object, SubLayer, Callout = NULL;
    PFWPK_ENGINE Engine;
    UINT64 Weight;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(sd);

    if (!filter)
        return STATUS_FWP_NULL_POINTER;

    if (!filter->displayData.name)
        return STATUS_FWP_NULL_DISPLAY_NAME;

    if (filter->numFilterConditions && !filter->filterCondition)
        return STATUS_FWP_NULL_POINTER;

    if (FwpkIsNullGuid(&filter->layerKey))
        return STATUS_FWP_LAYER_NOT_FOUND;

    Status = FwpkReadWeight(&filter->weight, &Weight);
    if (!NT_SUCCESS(Status))
        return Status;

    switch (filter->action.type)
    {
        case FWP_ACTION_BLOCK:
        case FWP_ACTION_PERMIT:
        case FWP_ACTION_CALLOUT_TERMINATING:
        case FWP_ACTION_CALLOUT_INSPECTION:
        case FWP_ACTION_CALLOUT_UNKNOWN:
            break;

        default:
            return STATUS_FWP_INVALID_ACTION_TYPE;
    }

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Status = FwpkCheckProvider(filter->providerKey);
    if (!NT_SUCCESS(Status))
        goto Quit;

    SubLayer = NULL;
    if (!FwpkIsNullGuid(&filter->subLayerKey) && !IsEqualGUID(&filter->subLayerKey, &FWPM_SUBLAYER_UNIVERSAL))
    {
        SubLayer = FwpkFindByKey(FwpkSubLayer, &filter->subLayerKey);
        if (!SubLayer)
        {
            Status = STATUS_FWP_SUBLAYER_NOT_FOUND;
            goto Quit;
        }
    }

    if (filter->action.type & FWP_ACTION_FLAG_CALLOUT)
    {
        Callout = FwpkFindByKey(FwpkCallout, &filter->action.calloutKey);
        if (!Callout)
        {
            Status = STATUS_FWP_CALLOUT_NOT_FOUND;
            goto Quit;
        }

        if (!IsEqualGUID(&Callout->Layer, &filter->layerKey))
        {
            Status = STATUS_FWP_INCOMPATIBLE_LAYER;
            goto Quit;
        }
    }

    if ((filter->flags & FWPM_FILTER_FLAG_HAS_PROVIDER_CONTEXT) &&
        !FwpkFindByKey(FwpkProviderContext, &filter->providerContextKey))
    {
        Status = STATUS_FWP_PROVIDER_CONTEXT_NOT_FOUND;
        goto Quit;
    }

    Status = FwpkCreateObject(Engine, FwpkFilter, &filter->filterKey, &Object);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Object->Id = FwpkNextId++;
    Object->Layer = filter->layerKey;
    Object->SubLayer = SubLayer ? SubLayer->Key : FWPM_SUBLAYER_UNIVERSAL;
    Object->Weight = SubLayer ? SubLayer->Weight : 0;
    Object->Action = filter->action.type;
    Object->Flags = (UINT16)filter->flags;
    Object->FilterWeight = Weight;
    Object->Context = (filter->flags & FWPM_FILTER_FLAG_HAS_PROVIDER_CONTEXT) ? 0 : filter->rawContext;
    if (Callout)
        Object->Callout = Callout->Key;

    /* The callout may refuse the filter */
    Status = FwpkNotifyCallout(Object, FWPS_CALLOUT_NOTIFY_ADD_FILTER);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Object, TAG_FWPK);
        goto Quit;
    }

    FwpkInsertObject(Object);
    if (id)
        *id = Object->Id;

Quit:
    FwpkRelease();
    return Status;
}

static
NTSTATUS
FwpkDeleteById(
    _In_ HANDLE EngineHandle,
    _In_ FWPK_OBJECT_TYPE Type,
    _In_ UINT64 Id,
    _In_ NTSTATUS NotFound)
{
    PFWPK_ENGINE Engine;
    PFWPK_OBJECT Object;
    NTSTATUS Status = STATUS_SUCCESS;

    FwpkAcquire();

    Engine = FwpkLookupEngine(EngineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Object = FwpkFindById(Type, Id);
    if (!Object)
    {
        Status = NotFound;
        goto Quit;
    }

    if (Engine->InTransaction)
        Object->DeletedIn = Engine;
    else
        FwpkDestroyObject(Object);

Quit:
    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
FwpmFilterDeleteById0(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id)
{
    return FwpkDeleteById(engineHandle, FwpkFilter, id, STATUS_FWP_FILTER_NOT_FOUND);
}

/**
 * @remarks The policy the context carries is not kept, there is no keying module to use it.
 */
NTSTATUS
NTAPI
FwpmProviderContextAdd3(
    _In_ HANDLE engineHandle,
    _In_ const FWPM_PROVIDER_CONTEXT3 *providerContext,
    _In_opt_ PSECURITY_DESCRIPTOR sd,
    _Out_opt_ UINT64 *id)
{
    PFWPK_ENGINE Engine;
    PFWPK_OBJECT Object;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(sd);

    if (!providerContext)
        return STATUS_FWP_NULL_POINTER;

    if (!providerContext->displayData.name)
        return STATUS_FWP_NULL_DISPLAY_NAME;

    if ((ULONG)providerContext->type >= FWPM_PROVIDER_CONTEXT_TYPE_MAX)
        return STATUS_FWP_INVALID_ENUMERATOR;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Status = FwpkCheckProvider(providerContext->providerKey);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = FwpkCreateObject(Engine, FwpkProviderContext, &providerContext->providerContextKey, &Object);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Object->Id = FwpkNextId++;
    FwpkInsertObject(Object);

    if (id)
        *id = Object->Id;

Quit:
    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
FwpmProviderContextDeleteById0(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id)
{
    return FwpkDeleteById(engineHandle, FwpkProviderContext, id, STATUS_FWP_PROVIDER_CONTEXT_NOT_FOUND);
}

/**
 * @brief The engine runs inside this driver, so it is up as soon as the driver is.
 */
FWPM_SERVICE_STATE
NTAPI
FwpmBfeStateGet0(VOID)
{
    return FwpkInitialized ? FWPM_SERVICE_RUNNING : FWPM_SERVICE_STOPPED;
}

/**
 * @brief Asks to be told when the engine starts or stops. It never does while the driver is loaded.
 */
NTSTATUS
NTAPI
FwpmBfeStateSubscribeChanges0(
    _Inout_ PVOID deviceObject,
    _In_ FWPM_SERVICE_STATE_CHANGE_CALLBACK0 callback,
    _In_opt_ PVOID context,
    _Out_ HANDLE *changeHandle)
{
    PFWPK_BFE_SUBSCRIPTION Subscription;

    if (!deviceObject || !callback || !changeHandle)
        return STATUS_FWP_NULL_POINTER;

    Subscription = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Subscription), TAG_FWPK);
    if (!Subscription)
        return STATUS_NO_MEMORY;

    Subscription->Callback = callback;
    Subscription->Context = context;

    FwpkAcquire();
    InsertTailList(&FwpkBfeSubscriptions, &Subscription->Link);
    FwpkRelease();

    *changeHandle = (HANDLE)Subscription;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
FwpmBfeStateUnsubscribeChanges0(
    _Inout_ HANDLE changeHandle)
{
    PFWPK_BFE_SUBSCRIPTION Subscription = NULL;
    PLIST_ENTRY Link;

    FwpkAcquire();
    for (Link = FwpkBfeSubscriptions.Flink; Link != &FwpkBfeSubscriptions; Link = Link->Flink)
    {
        if ((HANDLE)CONTAINING_RECORD(Link, FWPK_BFE_SUBSCRIPTION, Link) == changeHandle)
        {
            Subscription = CONTAINING_RECORD(Link, FWPK_BFE_SUBSCRIPTION, Link);
            RemoveEntryList(&Subscription->Link);
            break;
        }
    }
    FwpkRelease();

    if (!Subscription)
        return STATUS_INVALID_HANDLE;

    ExFreePoolWithTag(Subscription, TAG_FWPK);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DllInitialize(
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    if (FwpkInitialized)
        return STATUS_SUCCESS;

    Status = ExInitializeResourceLite(&FwpkLock);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeListHead(&FwpkEngines);
    InitializeListHead(&FwpkObjects);
    InitializeListHead(&FwpkBfeSubscriptions);
    FwpkInitializeCallouts();

    FwpkInitialized = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DllUnload(VOID)
{
    if (FwpkInitialized)
    {
        FwpkInitialized = FALSE;
        ExDeleteResourceLite(&FwpkLock);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);

    return DllInitialize(RegistryPath);
}
