/*
 * PROJECT:     ReactOS Filter Engine Client
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IPsec security association contexts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A context goes through its states the way the engine drives it: created
 * for an outbound traffic description, given an inbound SPI, then an inbound
 * and an outbound bundle. The stack has no IPsec, so nothing is protected,
 * and the key material of the bundles is not kept.
 */

#include "fwpkp.h"

#define NDEBUG
#include <debug.h>

#define FWPK_FIRST_SA_CONTEXT_ID    1
#define FWPK_MINIMUM_SPI            0x100

typedef struct _FWPK_SA_CONTEXT
{
    LIST_ENTRY Link;
    UINT64 Id;
    PFWPK_ENGINE Owner;
    IPSEC_TRAFFIC1 OutboundTraffic;
    IPSEC_TRAFFIC1 InboundTraffic;
    IPSEC_VIRTUAL_IF_TUNNEL_INFO0 TunnelInfo;
    IPSEC_SA_SPI Spi;
    BOOLEAN HasSpi;
    BOOLEAN HasInbound;
    BOOLEAN HasOutbound;
    IPSEC_SA_BUNDLE1 Inbound;
    IPSEC_SA_BUNDLE1 Outbound;
} FWPK_SA_CONTEXT, *PFWPK_SA_CONTEXT;

typedef struct _FWPK_ENUM_ITEM
{
    UINT64 ContextId;
    FWP_DIRECTION Direction;
} FWPK_ENUM_ITEM, *PFWPK_ENUM_ITEM;

typedef struct _FWPK_ENUM
{
    LIST_ENTRY Link;
    BOOLEAN Contexts;
    ULONG Count;
    ULONG Position;
    FWPK_ENUM_ITEM Items[ANYSIZE_ARRAY];
} FWPK_ENUM, *PFWPK_ENUM;

static LIST_ENTRY FwpkSaContexts = { &FwpkSaContexts, &FwpkSaContexts };
static UINT64 FwpkNextSaContextId = FWPK_FIRST_SA_CONTEXT_ID;
static ULONG FwpkSpiSeed;
static UINT32 FwpkSasAdded;
static UINT32 FwpkSasDeleted;

/* Caller holds the lock */
static
PFWPK_SA_CONTEXT
FwpkFindSaContext(
    _In_ UINT64 Id)
{
    PFWPK_SA_CONTEXT Context;
    PLIST_ENTRY Link;

    for (Link = FwpkSaContexts.Flink; Link != &FwpkSaContexts; Link = Link->Flink)
    {
        Context = CONTAINING_RECORD(Link, FWPK_SA_CONTEXT, Link);
        if (Context->Id == Id)
            return Context;
    }

    return NULL;
}

static
BOOLEAN
FwpkSpiInUse(
    _In_ IPSEC_SA_SPI Spi)
{
    PFWPK_SA_CONTEXT Context;
    PLIST_ENTRY Link;

    for (Link = FwpkSaContexts.Flink; Link != &FwpkSaContexts; Link = Link->Flink)
    {
        Context = CONTAINING_RECORD(Link, FWPK_SA_CONTEXT, Link);
        if (Context->HasSpi && Context->Spi == Spi)
            return TRUE;
    }

    return FALSE;
}

static
VOID
FwpkFreeSaContext(
    _In_ PFWPK_SA_CONTEXT Context)
{
    FwpkSasDeleted += (Context->HasInbound ? 1 : 0) + (Context->HasOutbound ? 1 : 0);
    RemoveEntryList(&Context->Link);
    ExFreePoolWithTag(Context, TAG_FWPK);
}

/* Caller holds the lock. The contexts and enumerations of a session end with it */
VOID
FwpkIpsecEngineClosed(
    _In_ PFWPK_ENGINE Engine)
{
    PFWPK_SA_CONTEXT Context;
    PLIST_ENTRY Link, Next;

    for (Link = FwpkSaContexts.Flink; Link != &FwpkSaContexts; Link = Next)
    {
        Next = Link->Flink;
        Context = CONTAINING_RECORD(Link, FWPK_SA_CONTEXT, Link);
        if (Context->Owner == Engine)
            FwpkFreeSaContext(Context);
    }

    while (!IsListEmpty(&Engine->Enums))
    {
        Link = RemoveHeadList(&Engine->Enums);
        ExFreePoolWithTag(CONTAINING_RECORD(Link, FWPK_ENUM, Link), TAG_FWPK);
    }
}

static
NTSTATUS
FwpkCheckTraffic(
    _In_ const IPSEC_TRAFFIC1 *Traffic)
{
    if (Traffic->ipVersion != FWP_IP_VERSION_V4 && Traffic->ipVersion != FWP_IP_VERSION_V6)
        return STATUS_FWP_INVALID_ENUMERATOR;

    if ((ULONG)Traffic->trafficType >= IPSEC_TRAFFIC_TYPE_MAX)
        return STATUS_FWP_INVALID_ENUMERATOR;

    return STATUS_SUCCESS;
}

/* Caller holds the lock */
static
NTSTATUS
FwpkLookupSaContext(
    _In_ HANDLE EngineHandle,
    _In_ UINT64 Id,
    _Out_ PFWPK_SA_CONTEXT *Context)
{
    if (!FwpkLookupEngine(EngineHandle))
        return STATUS_INVALID_HANDLE;

    *Context = FwpkFindSaContext(Id);
    return *Context ? STATUS_SUCCESS : STATUS_FWP_NOT_FOUND;
}

/**
 * @brief Creates an SA context for the outbound traffic it protects.
 *
 * @param[out] inboundFilterId
 * Receives the filter of the traffic, the one inbound packets match as well.
 */
NTSTATUS
NTAPI
IPsecSaContextCreate1(
    _In_ HANDLE engineHandle,
    _In_ const IPSEC_TRAFFIC1 *outboundTraffic,
    _In_opt_ const IPSEC_VIRTUAL_IF_TUNNEL_INFO0 *virtualIfTunnelInfo,
    _Out_opt_ UINT64 *inboundFilterId,
    _Out_ UINT64 *id)
{
    PFWPK_SA_CONTEXT Context;
    PFWPK_ENGINE Engine;
    NTSTATUS Status;

    if (!outboundTraffic || !id)
        return STATUS_FWP_NULL_POINTER;

    Status = FwpkCheckTraffic(outboundTraffic);
    if (!NT_SUCCESS(Status))
        return Status;

    Context = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Context), TAG_FWPK);
    if (!Context)
        return STATUS_NO_MEMORY;

    Context->OutboundTraffic = *outboundTraffic;
    if (virtualIfTunnelInfo)
        Context->TunnelInfo = *virtualIfTunnelInfo;

    FwpkAcquire();

    Engine = FwpkLookupEngine(engineHandle);
    if (!Engine)
    {
        FwpkRelease();
        ExFreePoolWithTag(Context, TAG_FWPK);
        return STATUS_INVALID_HANDLE;
    }

    Context->Owner = Engine;
    Context->Id = FwpkNextSaContextId++;
    InsertTailList(&FwpkSaContexts, &Context->Link);

    *id = Context->Id;
    if (inboundFilterId)
        *inboundFilterId = outboundTraffic->ipsecFilterId;

    FwpkRelease();
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IPsecSaContextDeleteById0(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id)
{
    PFWPK_SA_CONTEXT Context;
    NTSTATUS Status;

    FwpkAcquire();

    Status = FwpkLookupSaContext(engineHandle, id, &Context);
    if (NT_SUCCESS(Status))
        FwpkFreeSaContext(Context);

    FwpkRelease();
    return Status;
}

/**
 * @brief Picks the inbound SPI of a context, one no other context uses.
 */
NTSTATUS
NTAPI
IPsecSaContextGetSpi1(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id,
    _In_ const IPSEC_GETSPI1 *getSpi,
    _Out_ IPSEC_SA_SPI *inboundSpi)
{
    PFWPK_SA_CONTEXT Context;
    IPSEC_SA_SPI Spi;
    NTSTATUS Status;

    if (!getSpi || !inboundSpi)
        return STATUS_FWP_NULL_POINTER;

    Status = FwpkCheckTraffic(&getSpi->inboundIpsecTraffic);
    if (!NT_SUCCESS(Status))
        return Status;

    FwpkAcquire();

    Status = FwpkLookupSaContext(engineHandle, id, &Context);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Context->HasSpi)
    {
        Status = STATUS_FWP_INCOMPATIBLE_SA_STATE;
        goto Quit;
    }

    if (!FwpkSpiSeed)
        FwpkSpiSeed = (ULONG)KeQueryInterruptTime();

    do
    {
        Spi = RtlRandomEx(&FwpkSpiSeed);
    } while (Spi < FWPK_MINIMUM_SPI || FwpkSpiInUse(Spi));

    Context->InboundTraffic = getSpi->inboundIpsecTraffic;
    Context->Spi = Spi;
    Context->HasSpi = TRUE;
    *inboundSpi = Spi;

Quit:
    FwpkRelease();
    return Status;
}

/**
 * @brief Gives a context an inbound SPI the caller chose.
 * @return STATUS_FWP_INVALID_PARAMETER for an SPI below 256, STATUS_FWP_ALREADY_EXISTS for one in use.
 */
NTSTATUS
NTAPI
IPsecSaContextSetSpi0(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id,
    _In_ const IPSEC_GETSPI1 *getSpi,
    _In_ IPSEC_SA_SPI inboundSpi)
{
    PFWPK_SA_CONTEXT Context;
    NTSTATUS Status;

    if (!getSpi)
        return STATUS_FWP_NULL_POINTER;

    if (inboundSpi < FWPK_MINIMUM_SPI)
        return STATUS_FWP_INVALID_PARAMETER;

    Status = FwpkCheckTraffic(&getSpi->inboundIpsecTraffic);
    if (!NT_SUCCESS(Status))
        return Status;

    FwpkAcquire();

    Status = FwpkLookupSaContext(engineHandle, id, &Context);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Context->HasSpi)
        Status = STATUS_FWP_INCOMPATIBLE_SA_STATE;
    else if (FwpkSpiInUse(inboundSpi))
        Status = STATUS_FWP_ALREADY_EXISTS;

    if (!NT_SUCCESS(Status))
        goto Quit;

    Context->InboundTraffic = getSpi->inboundIpsecTraffic;
    Context->Spi = inboundSpi;
    Context->HasSpi = TRUE;

Quit:
    FwpkRelease();
    return Status;
}

static
VOID
FwpkKeepBundle(
    _Out_ IPSEC_SA_BUNDLE1 *Kept,
    _In_ const IPSEC_SA_BUNDLE1 *Bundle)
{
    *Kept = *Bundle;

    /* What these point to belongs to the caller and is gone after the call */
    Kept->ipsecId = NULL;
    Kept->numSAs = 0;
    Kept->saList = NULL;
    Kept->keyModuleState = NULL;
}

static
NTSTATUS
FwpkAddBundle(
    _In_ HANDLE EngineHandle,
    _In_ UINT64 Id,
    _In_ const IPSEC_SA_BUNDLE1 *Bundle,
    _In_ FWP_DIRECTION Direction)
{
    PFWPK_SA_CONTEXT Context;
    NTSTATUS Status;

    if (!Bundle)
        return STATUS_FWP_NULL_POINTER;

    if (!Bundle->numSAs)
        return STATUS_FWP_ZERO_LENGTH_ARRAY;

    if (!Bundle->saList)
        return STATUS_FWP_NULL_POINTER;

    FwpkAcquire();

    Status = FwpkLookupSaContext(EngineHandle, Id, &Context);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* The inbound SA needs the SPI, the outbound one comes after the inbound one */
    if (Direction == FWP_DIRECTION_INBOUND)
    {
        if (!Context->HasSpi || Context->HasInbound)
        {
            Status = STATUS_FWP_INCOMPATIBLE_SA_STATE;
            goto Quit;
        }

        FwpkKeepBundle(&Context->Inbound, Bundle);
        Context->HasInbound = TRUE;
    }
    else
    {
        if (!Context->HasInbound || Context->HasOutbound)
        {
            Status = STATUS_FWP_INCOMPATIBLE_SA_STATE;
            goto Quit;
        }

        FwpkKeepBundle(&Context->Outbound, Bundle);
        Context->HasOutbound = TRUE;
    }

    FwpkSasAdded++;

Quit:
    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
IPsecSaContextAddInbound1(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id,
    _In_ const IPSEC_SA_BUNDLE1 *inboundBundle)
{
    return FwpkAddBundle(engineHandle, id, inboundBundle, FWP_DIRECTION_INBOUND);
}

NTSTATUS
NTAPI
IPsecSaContextAddOutbound1(
    _In_ HANDLE engineHandle,
    _In_ UINT64 id,
    _In_ const IPSEC_SA_BUNDLE1 *outboundBundle)
{
    return FwpkAddBundle(engineHandle, id, outboundBundle, FWP_DIRECTION_OUTBOUND);
}

/**
 * @brief Takes a snapshot of what an enumeration hands out.
 * @remarks Context enumerations list every context, the subnets of the template are not compared.
 */
static
NTSTATUS
FwpkCreateEnum(
    _In_ HANDLE EngineHandle,
    _In_ BOOLEAN Contexts,
    _In_opt_ const IPSEC_SA_ENUM_TEMPLATE0 *SaTemplate,
    _Out_ HANDLE *EnumHandle)
{
    PFWPK_SA_CONTEXT Context;
    PFWPK_ENGINE Engine;
    PFWPK_ENUM Enum;
    PLIST_ENTRY Link;
    ULONG Count = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!EnumHandle)
        return STATUS_FWP_NULL_POINTER;

    *EnumHandle = NULL;

    if (SaTemplate && (ULONG)SaTemplate->saDirection >= FWP_DIRECTION_MAX)
        return STATUS_FWP_INVALID_ENUMERATOR;

    FwpkAcquire();

    Engine = FwpkLookupEngine(EngineHandle);
    if (!Engine)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    for (Link = FwpkSaContexts.Flink; Link != &FwpkSaContexts; Link = Link->Flink)
        Count += 2;

    Enum = ExAllocatePoolZero(NonPagedPoolNx,
                              FIELD_OFFSET(FWPK_ENUM, Items) + max(Count, 1) * sizeof(FWPK_ENUM_ITEM),
                              TAG_FWPK);
    if (!Enum)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Enum->Contexts = Contexts;
    for (Link = FwpkSaContexts.Flink; Link != &FwpkSaContexts; Link = Link->Flink)
    {
        Context = CONTAINING_RECORD(Link, FWPK_SA_CONTEXT, Link);

        if (Contexts)
        {
            Enum->Items[Enum->Count++].ContextId = Context->Id;
            continue;
        }

        /* One SA per direction that has a bundle */
        if (Context->HasInbound && (!SaTemplate || SaTemplate->saDirection == FWP_DIRECTION_INBOUND))
        {
            Enum->Items[Enum->Count].ContextId = Context->Id;
            Enum->Items[Enum->Count++].Direction = FWP_DIRECTION_INBOUND;
        }
        if (Context->HasOutbound && (!SaTemplate || SaTemplate->saDirection == FWP_DIRECTION_OUTBOUND))
        {
            Enum->Items[Enum->Count].ContextId = Context->Id;
            Enum->Items[Enum->Count++].Direction = FWP_DIRECTION_OUTBOUND;
        }
    }

    InsertTailList(&Engine->Enums, &Enum->Link);
    *EnumHandle = (HANDLE)Enum;

Quit:
    FwpkRelease();
    return Status;
}

/* Caller holds the lock */
static
PFWPK_ENUM
FwpkLookupEnum(
    _In_ HANDLE EngineHandle,
    _In_ HANDLE EnumHandle,
    _In_ BOOLEAN Contexts,
    _Out_ PNTSTATUS Status)
{
    PFWPK_ENGINE Engine;
    PFWPK_ENUM Enum;
    PLIST_ENTRY Link;

    Engine = FwpkLookupEngine(EngineHandle);
    if (!Engine)
    {
        *Status = STATUS_INVALID_HANDLE;
        return NULL;
    }

    for (Link = Engine->Enums.Flink; Link != &Engine->Enums; Link = Link->Flink)
    {
        Enum = CONTAINING_RECORD(Link, FWPK_ENUM, Link);
        if ((HANDLE)Enum == EnumHandle && Enum->Contexts == Contexts)
        {
            *Status = STATUS_SUCCESS;
            return Enum;
        }
    }

    *Status = STATUS_INVALID_HANDLE;
    return NULL;
}

static
VOID
FwpkFillDetails(
    _Out_ IPSEC_SA_DETAILS1 *Details,
    _In_ PFWPK_SA_CONTEXT Context,
    _In_ FWP_DIRECTION Direction)
{
    BOOLEAN Inbound = (Direction == FWP_DIRECTION_INBOUND);

    Details->saDirection = Direction;
    Details->traffic = Inbound ? Context->InboundTraffic : Context->OutboundTraffic;
    Details->ipVersion = Details->traffic.ipVersion;
    Details->saBundle = Inbound ? Context->Inbound : Context->Outbound;
    Details->virtualIfTunnelInfo = Context->TunnelInfo;
}

NTSTATUS
NTAPI
IPsecSaContextCreateEnumHandle0(
    _In_ HANDLE engineHandle,
    _In_opt_ const IPSEC_SA_CONTEXT_ENUM_TEMPLATE0 *enumTemplate,
    _Out_ HANDLE *enumHandle)
{
    UNREFERENCED_PARAMETER(enumTemplate);

    return FwpkCreateEnum(engineHandle, TRUE, NULL, enumHandle);
}

/**
 * @brief Hands out the next SA contexts. The caller frees the array with FwpmFreeMemory0.
 */
NTSTATUS
NTAPI
IPsecSaContextEnum1(
    _In_ HANDLE engineHandle,
    _In_ HANDLE enumHandle,
    _In_ UINT32 numEntriesRequested,
    _Outptr_result_buffer_(*numEntriesReturned) IPSEC_SA_CONTEXT1 ***entries,
    _Out_ UINT32 *numEntriesReturned)
{
    IPSEC_SA_CONTEXT1 **Array;
    IPSEC_SA_CONTEXT1 *Entry;
    IPSEC_SA_DETAILS1 *Details;
    PFWPK_SA_CONTEXT Context;
    PFWPK_ENUM Enum;
    ULONG Wanted, Index;
    PUCHAR Block;
    NTSTATUS Status;

    if (!entries || !numEntriesReturned)
        return STATUS_FWP_NULL_POINTER;

    *entries = NULL;
    *numEntriesReturned = 0;

    FwpkAcquire();

    Enum = FwpkLookupEnum(engineHandle, enumHandle, TRUE, &Status);
    if (!Enum)
        goto Quit;

    Wanted = min(numEntriesRequested, Enum->Count - Enum->Position);
    if (!Wanted)
        goto Quit;

    /* One block holds the array, the contexts and their details */
    Block = FwpkAllocateReturned(Wanted * (sizeof(*Array) + sizeof(*Entry) + 2 * sizeof(*Details)));
    if (!Block)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Array = (IPSEC_SA_CONTEXT1 **)Block;
    Entry = (IPSEC_SA_CONTEXT1 *)(Block + Wanted * sizeof(*Array));
    Details = (IPSEC_SA_DETAILS1 *)(Block + Wanted * (sizeof(*Array) + sizeof(*Entry)));

    for (Index = 0; Index < Wanted; Index++, Enum->Position++)
    {
        Array[Index] = &Entry[Index];
        Entry[Index].saContextId = Enum->Items[Enum->Position].ContextId;

        /* A context deleted since the snapshot still shows its identifier, with no SAs */
        Context = FwpkFindSaContext(Entry[Index].saContextId);
        if (!Context)
            continue;

        if (Context->HasInbound)
        {
            Entry[Index].inboundSa = &Details[2 * Index];
            FwpkFillDetails(Entry[Index].inboundSa, Context, FWP_DIRECTION_INBOUND);
        }
        if (Context->HasOutbound)
        {
            Entry[Index].outboundSa = &Details[2 * Index + 1];
            FwpkFillDetails(Entry[Index].outboundSa, Context, FWP_DIRECTION_OUTBOUND);
        }
    }

    *entries = Array;
    *numEntriesReturned = Wanted;

Quit:
    FwpkRelease();
    return Status;
}

static
NTSTATUS
FwpkDestroyEnum(
    _In_ HANDLE EngineHandle,
    _In_ HANDLE EnumHandle,
    _In_ BOOLEAN Contexts)
{
    PFWPK_ENUM Enum;
    NTSTATUS Status;

    FwpkAcquire();

    Enum = FwpkLookupEnum(EngineHandle, EnumHandle, Contexts, &Status);
    if (Enum)
        RemoveEntryList(&Enum->Link);

    FwpkRelease();

    if (Enum)
        ExFreePoolWithTag(Enum, TAG_FWPK);

    return Status;
}

NTSTATUS
NTAPI
IPsecSaContextDestroyEnumHandle0(
    _In_ HANDLE engineHandle,
    _Inout_ HANDLE enumHandle)
{
    return FwpkDestroyEnum(engineHandle, enumHandle, TRUE);
}

NTSTATUS
NTAPI
IPsecSaCreateEnumHandle0(
    _In_ HANDLE engineHandle,
    _In_opt_ const IPSEC_SA_ENUM_TEMPLATE0 *enumTemplate,
    _Out_ HANDLE *enumHandle)
{
    return FwpkCreateEnum(engineHandle, FALSE, enumTemplate, enumHandle);
}

/**
 * @brief Hands out the next SAs, one per direction of a context. Freed with FwpmFreeMemory0.
 */
NTSTATUS
NTAPI
IPsecSaEnum1(
    _In_ HANDLE engineHandle,
    _In_ HANDLE enumHandle,
    _In_ UINT32 numEntriesRequested,
    _Outptr_result_buffer_(*numEntriesReturned) IPSEC_SA_DETAILS1 ***entries,
    _Out_ UINT32 *numEntriesReturned)
{
    IPSEC_SA_DETAILS1 **Array;
    IPSEC_SA_DETAILS1 *Details;
    PFWPK_SA_CONTEXT Context;
    PFWPK_ENUM Enum;
    ULONG Wanted, Index, Returned = 0;
    NTSTATUS Status;

    if (!entries || !numEntriesReturned)
        return STATUS_FWP_NULL_POINTER;

    *entries = NULL;
    *numEntriesReturned = 0;

    FwpkAcquire();

    Enum = FwpkLookupEnum(engineHandle, enumHandle, FALSE, &Status);
    if (!Enum)
        goto Quit;

    Wanted = min(numEntriesRequested, Enum->Count - Enum->Position);
    if (!Wanted)
        goto Quit;

    Array = FwpkAllocateReturned(Wanted * (sizeof(*Array) + sizeof(*Details)));
    if (!Array)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Details = (IPSEC_SA_DETAILS1 *)(Array + Wanted);

    /* SAs deleted since the snapshot are skipped */
    for (Index = 0; Index < Wanted; Index++, Enum->Position++)
    {
        Context = FwpkFindSaContext(Enum->Items[Enum->Position].ContextId);
        if (!Context)
            continue;

        FwpkFillDetails(&Details[Returned], Context, Enum->Items[Enum->Position].Direction);
        Array[Returned] = &Details[Returned];
        Returned++;
    }

    if (Returned)
    {
        *entries = Array;
        *numEntriesReturned = Returned;
    }
    else
    {
        ExFreePoolWithTag(Array, TAG_FWPK_ENUM);
    }

Quit:
    FwpkRelease();
    return Status;
}

NTSTATUS
NTAPI
IPsecSaDestroyEnumHandle0(
    _In_ HANDLE engineHandle,
    _Inout_ HANDLE enumHandle)
{
    return FwpkDestroyEnum(engineHandle, enumHandle, FALSE);
}

/**
 * @brief Reports the SA counts. No traffic goes through IPsec, so the packet and byte counters are zero.
 */
NTSTATUS
NTAPI
IPsecGetStatistics0(
    _In_ HANDLE engineHandle,
    _Out_ IPSEC_STATISTICS0 *ipsecStatistics)
{
    PFWPK_SA_CONTEXT Context;
    PLIST_ENTRY Link;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!ipsecStatistics)
        return STATUS_FWP_NULL_POINTER;

    RtlZeroMemory(ipsecStatistics, sizeof(*ipsecStatistics));

    FwpkAcquire();

    if (!FwpkLookupEngine(engineHandle))
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    for (Link = FwpkSaContexts.Flink; Link != &FwpkSaContexts; Link = Link->Flink)
    {
        Context = CONTAINING_RECORD(Link, FWPK_SA_CONTEXT, Link);

        ipsecStatistics->aggregateSaStatistics.activeSas += Context->HasInbound + Context->HasOutbound;
        if (Context->HasSpi && !Context->HasOutbound)
            ipsecStatistics->aggregateSaStatistics.pendingSaNegotiations++;
        if (Context->HasOutbound && Context->OutboundTraffic.trafficType == IPSEC_TRAFFIC_TYPE_TUNNEL)
            ipsecStatistics->aggregateSaStatistics.activeTunnels++;
    }

    ipsecStatistics->aggregateSaStatistics.totalSasAdded = FwpkSasAdded;
    ipsecStatistics->aggregateSaStatistics.totalSasDeleted = FwpkSasDeleted;

Quit:
    FwpkRelease();
    return Status;
}
