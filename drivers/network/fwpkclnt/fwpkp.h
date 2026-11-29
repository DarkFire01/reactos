/*
 * PROJECT:     ReactOS Filter Engine Client
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <ndis.h>
#include <ws2def.h>
#include <ifdef.h>
#include <initguid.h>
#include <fwpmk.h>
#include <fwpsk.h>

#define TAG_FWPK            'kpwF'
#define TAG_FWPK_ENUM       'epwF'

typedef enum _FWPK_OBJECT_TYPE
{
    FwpkProvider,
    FwpkSubLayer,
    FwpkCallout,
    FwpkFilter,
    FwpkProviderContext
} FWPK_OBJECT_TYPE;

typedef struct _FWPK_ENGINE
{
    LIST_ENTRY Link;
    BOOLEAN Dynamic;
    BOOLEAN InTransaction;
    LIST_ENTRY Enums;
} FWPK_ENGINE, *PFWPK_ENGINE;

/* One object of the management store, the fields that do not apply to its type stay zero */
typedef struct _FWPK_OBJECT
{
    LIST_ENTRY Link;
    FWPK_OBJECT_TYPE Type;
    GUID Key;
    UINT64 Id;
    PFWPK_ENGINE Owner;
    PFWPK_ENGINE AddedIn;
    PFWPK_ENGINE DeletedIn;
    GUID Layer;
    GUID SubLayer;
    GUID Callout;
    FWP_ACTION_TYPE Action;
    UINT16 Weight;
    UINT16 Flags;
    UINT64 FilterWeight;
    UINT64 Context;
} FWPK_OBJECT, *PFWPK_OBJECT;

/* fwpm.c */
extern ERESOURCE FwpkLock;

VOID FwpkAcquire(VOID);
VOID FwpkRelease(VOID);
PFWPK_ENGINE FwpkLookupEngine(_In_opt_ HANDLE EngineHandle);
PFWPK_OBJECT FwpkFindByKey(_In_ FWPK_OBJECT_TYPE Type, _In_ const GUID *Key);
PVOID FwpkAllocateReturned(_In_ SIZE_T Size);
VOID FwpkAnnounceFilters(_In_ const GUID *CalloutKey);

/* fwps.c */
NTSTATUS FwpkCalloutIdForKey(_In_ const GUID *Key, _Out_ PUINT32 Id);
VOID FwpkReleaseCalloutKey(_In_ const GUID *Key);
NTSTATUS FwpkNotifyCallout(_In_ PFWPK_OBJECT Filter, _In_ FWPS_CALLOUT_NOTIFY_TYPE Type);
VOID FwpkInitializeCallouts(VOID);

/* ipsec.c */
VOID FwpkIpsecEngineClosed(_In_ PFWPK_ENGINE Engine);
