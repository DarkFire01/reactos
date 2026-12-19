/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Credential and context handle table
 */

#include "schanp.h"

typedef struct _SCHAN_SLOT
{
    PSCHAN_OBJECT Object;
    ULONG Generation;
} SCHAN_SLOT, *PSCHAN_SLOT;

static CRITICAL_SECTION SchanHandleLock;
static PSCHAN_SLOT SchanSlots;
static ULONG SchanSlotCount;

BOOLEAN
SchanHandleInit(VOID)
{
    return InitializeCriticalSectionAndSpinCount(&SchanHandleLock, 0) != FALSE;
}

VOID
SchanHandleTerm(VOID)
{
    SchanFree(SchanSlots);
    SchanSlots = NULL;
    SchanSlotCount = 0;
    DeleteCriticalSection(&SchanHandleLock);
}

BOOLEAN
SchanHandleInsert(
    _In_ PSCHAN_OBJECT Object,
    _Out_ PSecHandle Handle)
{
    PSCHAN_SLOT Slots;
    ULONG Index, NewCount;

    EnterCriticalSection(&SchanHandleLock);

    for (Index = 0; Index < SchanSlotCount; Index++)
    {
        if (!SchanSlots[Index].Object)
            break;
    }

    if (Index == SchanSlotCount)
    {
        NewCount = SchanSlotCount ? SchanSlotCount * 2 : 64;
        Slots = SchanAlloc(NewCount * sizeof(*Slots));
        if (!Slots)
        {
            LeaveCriticalSection(&SchanHandleLock);
            return FALSE;
        }
        if (SchanSlots)
        {
            CopyMemory(Slots, SchanSlots, SchanSlotCount * sizeof(*Slots));
            SchanFree(SchanSlots);
        }
        SchanSlots = Slots;
        SchanSlotCount = NewCount;
    }

    SchanSlots[Index].Object = Object;
    SchanSlots[Index].Generation++;
    Handle->dwLower = (ULONG_PTR)Index + 1;
    Handle->dwUpper = ((ULONG_PTR)SchanSlots[Index].Generation << 8) | Object->Type;

    LeaveCriticalSection(&SchanHandleLock);
    return TRUE;
}

static
PSCHAN_SLOT
SchanHandleLookup(
    _In_ PSecHandle Handle,
    _In_ ULONG Type)
{
    ULONG_PTR Index;
    PSCHAN_SLOT Slot;

    if (Handle->dwLower == 0 || Handle->dwLower > SchanSlotCount)
        return NULL;

    Index = Handle->dwLower - 1;
    Slot = &SchanSlots[Index];
    if (!Slot->Object || Slot->Object->Type != Type)
        return NULL;
    if (Handle->dwUpper != (((ULONG_PTR)Slot->Generation << 8) | Type))
        return NULL;
    return Slot;
}

PSCHAN_OBJECT
SchanHandleReference(
    _In_opt_ PSecHandle Handle,
    _In_ ULONG Type)
{
    PSCHAN_SLOT Slot;
    PSCHAN_OBJECT Object = NULL;

    if (!Handle)
        return NULL;

    EnterCriticalSection(&SchanHandleLock);
    Slot = SchanHandleLookup(Handle, Type);
    if (Slot)
    {
        Object = Slot->Object;
        InterlockedIncrement(&Object->RefCount);
    }
    LeaveCriticalSection(&SchanHandleLock);
    return Object;
}

PSCHAN_OBJECT
SchanHandleRemove(
    _In_ PSecHandle Handle,
    _In_ ULONG Type)
{
    PSCHAN_SLOT Slot;
    PSCHAN_OBJECT Object = NULL;

    EnterCriticalSection(&SchanHandleLock);
    Slot = SchanHandleLookup(Handle, Type);
    if (Slot)
    {
        Object = Slot->Object;
        Slot->Object = NULL;
    }
    LeaveCriticalSection(&SchanHandleLock);
    return Object;
}

VOID
SchanObjectRelease(
    _In_ PSCHAN_OBJECT Object)
{
    if (InterlockedDecrement(&Object->RefCount) != 0)
        return;

    if (Object->Type == SCHAN_HANDLE_CTX)
        SchanCtxDestroy((PSCHAN_CTX)Object);
    else
        SchanCredRelease((PSCHAN_CRED)Object);
}
