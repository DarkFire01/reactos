/*
 * PROJECT:     ReactOS Filter Engine Client
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Callout registration, packet injection and net buffer list helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "fwpkp.h"

#define NDEBUG
#include <debug.h>

#define FWPK_FIRST_CALLOUT_ID       0x100
#define FWPK_INJECTION_TYPES        0x0000003F

/* The runtime identifier of a callout key, shared by the store and the registered callout */
typedef struct _FWPK_CALLOUT_ENTRY
{
    LIST_ENTRY Link;
    GUID Key;
    UINT32 Id;
    ULONG StoreReferences;
    BOOLEAN Registered;
    FWPS_CALLOUT_NOTIFY_FN3 NotifyFn;
} FWPK_CALLOUT_ENTRY, *PFWPK_CALLOUT_ENTRY;

typedef struct _FWPK_INJECTION
{
    LIST_ENTRY Link;
    ADDRESS_FAMILY Family;
    UINT32 Flags;
} FWPK_INJECTION, *PFWPK_INJECTION;

static LIST_ENTRY FwpkCallouts;
static LIST_ENTRY FwpkInjections;
static UINT32 FwpkNextCalloutId = FWPK_FIRST_CALLOUT_ID;

VOID
FwpkInitializeCallouts(VOID)
{
    InitializeListHead(&FwpkCallouts);
    InitializeListHead(&FwpkInjections);
}

/* Caller holds the lock */
static
PFWPK_CALLOUT_ENTRY
FwpkFindCallout(
    _In_opt_ const GUID *Key,
    _In_ UINT32 Id)
{
    PFWPK_CALLOUT_ENTRY Entry;
    PLIST_ENTRY Link;

    for (Link = FwpkCallouts.Flink; Link != &FwpkCallouts; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, FWPK_CALLOUT_ENTRY, Link);
        if (Key ? IsEqualGUID(&Entry->Key, Key) : (Entry->Id == Id))
            return Entry;
    }

    return NULL;
}

static
PFWPK_CALLOUT_ENTRY
FwpkCreateCallout(
    _In_ const GUID *Key)
{
    PFWPK_CALLOUT_ENTRY Entry;

    Entry = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Entry), TAG_FWPK);
    if (!Entry)
        return NULL;

    Entry->Key = *Key;
    Entry->Id = FwpkNextCalloutId++;
    InsertTailList(&FwpkCallouts, &Entry->Link);
    return Entry;
}

static
VOID
FwpkDropCalloutIfUnused(
    _In_ PFWPK_CALLOUT_ENTRY Entry)
{
    if (Entry->StoreReferences || Entry->Registered)
        return;

    RemoveEntryList(&Entry->Link);
    ExFreePoolWithTag(Entry, TAG_FWPK);
}

/* Caller holds the lock */
NTSTATUS
FwpkCalloutIdForKey(
    _In_ const GUID *Key,
    _Out_ PUINT32 Id)
{
    PFWPK_CALLOUT_ENTRY Entry;

    Entry = FwpkFindCallout(Key, 0);
    if (!Entry)
        Entry = FwpkCreateCallout(Key);
    if (!Entry)
        return STATUS_NO_MEMORY;

    Entry->StoreReferences++;
    *Id = Entry->Id;
    return STATUS_SUCCESS;
}

/* Caller holds the lock */
VOID
FwpkReleaseCalloutKey(
    _In_ const GUID *Key)
{
    PFWPK_CALLOUT_ENTRY Entry = FwpkFindCallout(Key, 0);

    if (!Entry)
        return;

    Entry->StoreReferences--;
    FwpkDropCalloutIfUnused(Entry);
}

static
NTSTATUS
FwpkCallNotify(
    _In_ PFWPK_CALLOUT_ENTRY Entry,
    _In_ PFWPK_OBJECT Filter,
    _In_ FWPS_CALLOUT_NOTIFY_TYPE Type)
{
    FWPS_FILTER3 RuntimeFilter;
    UINT64 Weight = Filter->FilterWeight;

    RtlZeroMemory(&RuntimeFilter, sizeof(RuntimeFilter));
    RuntimeFilter.filterId = Filter->Id;
    RuntimeFilter.weight.type = FWP_UINT64;
    RuntimeFilter.weight.uint64 = &Weight;
    RuntimeFilter.subLayerWeight = Filter->Weight;
    RuntimeFilter.flags = Filter->Flags;
    RuntimeFilter.action.type = Filter->Action;
    RuntimeFilter.action.calloutId = Entry->Id;
    RuntimeFilter.context = Filter->Context;

    return Entry->NotifyFn(Type, &Filter->Key, &RuntimeFilter);
}

/**
 * @brief Tells the callout a filter names that the filter came or went.
 * @return What the callout answered for an added filter, STATUS_SUCCESS otherwise.
 * @remarks Caller holds the lock. The conditions are not handed to the callout.
 */
NTSTATUS
FwpkNotifyCallout(
    _In_ PFWPK_OBJECT Filter,
    _In_ FWPS_CALLOUT_NOTIFY_TYPE Type)
{
    PFWPK_CALLOUT_ENTRY Entry;
    NTSTATUS Status;

    if (!(Filter->Action & FWP_ACTION_FLAG_CALLOUT))
        return STATUS_SUCCESS;

    Entry = FwpkFindCallout(&Filter->Callout, 0);
    if (!Entry || !Entry->Registered || !Entry->NotifyFn)
        return STATUS_SUCCESS;

    Status = FwpkCallNotify(Entry, Filter, Type);
    return (Type == FWPS_CALLOUT_NOTIFY_ADD_FILTER) ? Status : STATUS_SUCCESS;
}

/**
 * @brief Registers the functions of a callout. Filters that already name it are announced to it.
 * @remarks The stack does not classify, so the classify function is never called.
 */
NTSTATUS
NTAPI
FwpsCalloutRegister3(
    _Inout_ PVOID deviceObject,
    _In_ const FWPS_CALLOUT3 *callout,
    _Out_opt_ UINT32 *calloutId)
{
    PFWPK_CALLOUT_ENTRY Entry;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!deviceObject || !callout || !callout->classifyFn || !callout->notifyFn)
        return STATUS_FWP_NULL_POINTER;

    FwpkAcquire();

    Entry = FwpkFindCallout(&callout->calloutKey, 0);
    if (Entry && Entry->Registered)
    {
        Status = STATUS_FWP_ALREADY_EXISTS;
        goto Quit;
    }

    if (!Entry)
        Entry = FwpkCreateCallout(&callout->calloutKey);
    if (!Entry)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Entry->Registered = TRUE;
    Entry->NotifyFn = callout->notifyFn;
    FwpkAnnounceFilters(&Entry->Key);

    if (calloutId)
        *calloutId = Entry->Id;

Quit:
    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
FwpsCalloutUnregisterById0(
    _In_ const UINT32 calloutId)
{
    PFWPK_CALLOUT_ENTRY Entry;
    NTSTATUS Status = STATUS_SUCCESS;

    FwpkAcquire();

    Entry = FwpkFindCallout(NULL, calloutId);
    if (!Entry || !Entry->Registered)
    {
        Status = STATUS_FWP_CALLOUT_NOT_FOUND;
    }
    else
    {
        Entry->Registered = FALSE;
        Entry->NotifyFn = NULL;
        FwpkDropCalloutIfUnused(Entry);
    }

    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
FwpsInjectionHandleCreate0(
    _In_opt_ ADDRESS_FAMILY addressFamily,
    _In_opt_ UINT32 flags,
    _Out_ HANDLE *injectionHandle)
{
    PFWPK_INJECTION Injection;

    if (!injectionHandle)
        return STATUS_FWP_NULL_POINTER;

    if ((flags & ~FWPK_INJECTION_TYPES) ||
        ((flags & FWPS_INJECTION_TYPE_L2) && flags != FWPS_INJECTION_TYPE_L2) ||
        (addressFamily != AF_UNSPEC && addressFamily != AF_INET && addressFamily != AF_INET6))
    {
        return STATUS_FWP_INVALID_PARAMETER;
    }

    Injection = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Injection), TAG_FWPK);
    if (!Injection)
        return STATUS_NO_MEMORY;

    Injection->Family = addressFamily;
    Injection->Flags = flags;

    FwpkAcquire();
    InsertTailList(&FwpkInjections, &Injection->Link);
    FwpkRelease();

    *injectionHandle = (HANDLE)Injection;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
FwpsInjectionHandleDestroy0(
    _In_ HANDLE injectionHandle)
{
    PFWPK_INJECTION Injection = NULL;
    PLIST_ENTRY Link;

    FwpkAcquire();
    for (Link = FwpkInjections.Flink; Link != &FwpkInjections; Link = Link->Flink)
    {
        if ((HANDLE)CONTAINING_RECORD(Link, FWPK_INJECTION, Link) == injectionHandle)
        {
            Injection = CONTAINING_RECORD(Link, FWPK_INJECTION, Link);
            RemoveEntryList(&Injection->Link);
            break;
        }
    }
    FwpkRelease();

    if (!Injection)
        return STATUS_INVALID_HANDLE;

    ExFreePoolWithTag(Injection, TAG_FWPK);
    return STATUS_SUCCESS;
}

/**
 * @brief Nothing gets injected into this stack, so no packet carries an injection mark.
 */
FWPS_PACKET_INJECTION_STATE
NTAPI
FwpsQueryPacketInjectionState0(
    _In_ HANDLE injectionHandle,
    _In_ const NET_BUFFER_LIST *netBufferList,
    _Out_opt_ HANDLE *injectionContext)
{
    UNREFERENCED_PARAMETER(injectionHandle);
    UNREFERENCED_PARAMETER(netBufferList);
    UNREFERENCED_PARAMETER(injectionContext);

    return FWPS_PACKET_NOT_INJECTED;
}

/**
 * @return
 * STATUS_NOT_SUPPORTED, the stack takes no injected packets. The completion
 * function is not called and the caller keeps the net buffer list.
 */
NTSTATUS
NTAPI
FwpsInjectNetworkSendAsync0(
    _In_ HANDLE injectionHandle,
    _In_opt_ HANDLE injectionContext,
    _In_ UINT32 flags,
    _In_ COMPARTMENT_ID compartmentId,
    _Inout_ NET_BUFFER_LIST *netBufferList,
    _In_ FWPS_INJECT_COMPLETE0 completionFn,
    _In_opt_ HANDLE completionContext)
{
    UNREFERENCED_PARAMETER(injectionContext);
    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(compartmentId);
    UNREFERENCED_PARAMETER(completionContext);

    if (!injectionHandle || !netBufferList || !completionFn)
        return STATUS_FWP_NULL_POINTER;

    return STATUS_NOT_SUPPORTED;
}

/**
 * @return STATUS_NOT_SUPPORTED, see FwpsInjectNetworkSendAsync0.
 */
NTSTATUS
NTAPI
FwpsInjectNetworkReceiveAsync0(
    _In_ HANDLE injectionHandle,
    _In_opt_ HANDLE injectionContext,
    _In_ UINT32 flags,
    _In_ COMPARTMENT_ID compartmentId,
    _In_ IF_INDEX interfaceIndex,
    _In_ IF_INDEX subInterfaceIndex,
    _Inout_ NET_BUFFER_LIST *netBufferList,
    _In_ FWPS_INJECT_COMPLETE0 completionFn,
    _In_opt_ HANDLE completionContext)
{
    UNREFERENCED_PARAMETER(injectionContext);
    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(compartmentId);
    UNREFERENCED_PARAMETER(interfaceIndex);
    UNREFERENCED_PARAMETER(subInterfaceIndex);
    UNREFERENCED_PARAMETER(completionContext);

    if (!injectionHandle || !netBufferList || !completionFn)
        return STATUS_FWP_NULL_POINTER;

    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
FwpsAllocateNetBufferAndNetBufferList0(
    _In_ NDIS_HANDLE poolHandle,
    _In_ USHORT contextSize,
    _In_ USHORT contextBackFill,
    _In_opt_ MDL *mdlChain,
    _In_ ULONG dataOffset,
    _In_ SIZE_T dataLength,
    _Outptr_ NET_BUFFER_LIST **netBufferList)
{
    PNET_BUFFER_LIST List;

    if (!poolHandle || !netBufferList)
        return STATUS_FWP_NULL_POINTER;

    List = NdisAllocateNetBufferAndNetBufferList(poolHandle,
                                                 contextSize,
                                                 contextBackFill,
                                                 mdlChain,
                                                 dataOffset,
                                                 dataLength);
    if (!List)
        return STATUS_NO_MEMORY;

    *netBufferList = List;
    return STATUS_SUCCESS;
}

VOID
NTAPI
FwpsFreeNetBufferList0(
    _In_ NET_BUFFER_LIST *netBufferList)
{
    if (netBufferList)
        NdisFreeNetBufferList(netBufferList);
}

/**
 * @brief Clones a net buffer list. The original counts the clone until FwpsFreeCloneNetBufferList0.
 */
NTSTATUS
NTAPI
FwpsAllocateCloneNetBufferList0(
    _Inout_ NET_BUFFER_LIST *originalNetBufferList,
    _In_opt_ NDIS_HANDLE netBufferListPoolHandle,
    _In_opt_ NDIS_HANDLE netBufferPoolHandle,
    _In_ ULONG allocateCloneFlags,
    _Outptr_ NET_BUFFER_LIST **netBufferList)
{
    PNET_BUFFER_LIST Clone;

    if (!originalNetBufferList || !netBufferList)
        return STATUS_FWP_NULL_POINTER;

    Clone = NdisAllocateCloneNetBufferList(originalNetBufferList,
                                           netBufferListPoolHandle,
                                           netBufferPoolHandle,
                                           allocateCloneFlags);
    if (!Clone)
        return STATUS_NO_MEMORY;

    Clone->ParentNetBufferList = originalNetBufferList;
    InterlockedIncrement(&originalNetBufferList->ChildRefCount);

    *netBufferList = Clone;
    return STATUS_SUCCESS;
}

VOID
NTAPI
FwpsFreeCloneNetBufferList0(
    _In_ NET_BUFFER_LIST *netBufferList,
    _In_ ULONG freeCloneFlags)
{
    PNET_BUFFER_LIST Parent;

    if (!netBufferList)
        return;

    Parent = netBufferList->ParentNetBufferList;
    if (Parent)
    {
        InterlockedDecrement(&Parent->ChildRefCount);
        netBufferList->ParentNetBufferList = NULL;
    }

    NdisFreeCloneNetBufferList(netBufferList, freeCloneFlags);
}

/**
 * @brief Attaches virtual interface tunnel details to a packet.
 * @remarks Only injection reads them, and the stack takes no injected packets, so they are not kept.
 */
NTSTATUS
NTAPI
FwpsVirtualIfTunnelInfoSet0(
    _Inout_ NET_BUFFER_LIST *netBufferList,
    _In_ const IPSEC_VIRTUAL_IF_TUNNEL_INFO0 *virtualIfTunnelInfo)
{
    if (!netBufferList || !virtualIfTunnelInfo)
        return STATUS_FWP_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}
