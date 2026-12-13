/*
 * PROJECT:     ReactOS Prefetch client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Page run allocator behind the offerable heap
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pfclient.h"

/* FUNCTIONS *****************************************************************/

VOID
PfspVaInitialize(
    _Out_ PPFS_OFFERABLE_HEAP Heap,
    _In_ SIZE_T Granularity,
    _In_ SIZE_T ReserveSize)
{
    ULONG Shift = 0;

    InitializeListHead(&Heap->Arenas);
    InitializeCriticalSection(&Heap->ArenaLock);
    Heap->ReservedPages = 0;

    while ((Granularity >> Shift) > 1)
        Shift++;

    Heap->PageShift = Shift;
    Heap->PageLimit = MAXULONG;
    Heap->ArenaPages = (ULONG)(ReserveSize >> Shift);
}

/* Carves Pages out of one arena and makes it the first one tried next time */
static
PVOID
PfspVaTakeFromArena(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _Inout_ PPFS_VA_ARENA Arena,
    _In_ ULONG Pages)
{
    ULONG Index;

    Index = RtlFindClearBitsAndSet(&Arena->Map, Pages, Arena->Hint);
    if (Index == MAXULONG)
        return NULL;

    if (Index + Pages < Arena->Map.SizeOfBitMap)
        Arena->Hint = Index + Pages;

    if (Heap->Arenas.Flink != &Arena->Link)
    {
        RemoveEntryList(&Arena->Link);
        InsertHeadList(&Heap->Arenas, &Arena->Link);
    }

    return Arena->Base + ((SIZE_T)Index << Heap->PageShift);
}

PVOID
PfspVaAllocate(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _In_ SIZE_T Size)
{
    ULONG Pages = (ULONG)(Size >> Heap->PageShift);
    ULONG RunPages;
    SIZE_T ArenaBytes;
    PPFS_VA_ARENA Arena;
    PLIST_ENTRY Entry;
    PVOID Result = NULL;

    EnterCriticalSection(&Heap->ArenaLock);

    for (Entry = Heap->Arenas.Flink; Entry != &Heap->Arenas; Entry = Entry->Flink)
    {
        Arena = CONTAINING_RECORD(Entry, PFS_VA_ARENA, Link);
        Result = PfspVaTakeFromArena(Heap, Arena, Pages);
        if (Result)
            goto Done;
    }

    /* Nothing free, reserve a new run rounded up to whole arena units */
    RunPages = (Pages + Heap->ArenaPages - 1) & ~(Heap->ArenaPages - 1);
    if (Heap->PageLimit - Heap->ReservedPages < RunPages)
        goto Done;

    ArenaBytes = FIELD_OFFSET(PFS_VA_ARENA, Bits) + ((RunPages + 31) / 32) * sizeof(ULONG);
    Arena = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ArenaBytes);
    if (!Arena)
        goto Done;

    Arena->Base = VirtualAlloc(NULL,
                               (SIZE_T)RunPages << Heap->PageShift,
                               MEM_RESERVE,
                               PAGE_READWRITE);
    if (!Arena->Base)
    {
        HeapFree(GetProcessHeap(), 0, Arena);
        goto Done;
    }

    RtlInitializeBitMap(&Arena->Map, Arena->Bits, RunPages);
    InsertHeadList(&Heap->Arenas, &Arena->Link);
    Heap->ReservedPages += RunPages;

    Result = PfspVaTakeFromArena(Heap, Arena, Pages);

Done:
    LeaveCriticalSection(&Heap->ArenaLock);
    return Result;
}

VOID
PfspVaFree(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    PUCHAR Block = Address;
    ULONG Pages = (ULONG)(Size >> Heap->PageShift);
    PPFS_VA_ARENA Arena = NULL;
    PPFS_VA_ARENA Release = NULL;
    PLIST_ENTRY Entry;
    SIZE_T Span;
    ULONG Index;

    EnterCriticalSection(&Heap->ArenaLock);

    for (Entry = Heap->Arenas.Flink; Entry != &Heap->Arenas; Entry = Entry->Flink)
    {
        Arena = CONTAINING_RECORD(Entry, PFS_VA_ARENA, Link);
        Span = (SIZE_T)Arena->Map.SizeOfBitMap << Heap->PageShift;
        if (Block >= Arena->Base && Block < Arena->Base + Span)
            break;
        Arena = NULL;
    }

    if (Arena)
    {
        Index = (ULONG)((Block - Arena->Base) >> Heap->PageShift);
        RtlClearBits(&Arena->Map, Index, Pages);
        Arena->Hint = Index;

        /* The last arena stays reserved, others go back once they are empty */
        if (Heap->Arenas.Flink != Heap->Arenas.Blink)
        {
            RemoveEntryList(&Arena->Link);
            if (RtlAreBitsClear(&Arena->Map, 0, Arena->Map.SizeOfBitMap))
            {
                Heap->ReservedPages -= Arena->Map.SizeOfBitMap;
                Release = Arena;
            }
            else
            {
                InsertHeadList(&Heap->Arenas, &Arena->Link);
            }
        }
    }

    LeaveCriticalSection(&Heap->ArenaLock);

    if (Release)
    {
        VirtualFree(Release->Base, 0, MEM_RELEASE);
        HeapFree(GetProcessHeap(), 0, Release);
    }
}

VOID
PfspVaCleanup(
    _Inout_ PPFS_OFFERABLE_HEAP Heap)
{
    PPFS_VA_ARENA Arena;
    PLIST_ENTRY Entry;

    while (!IsListEmpty(&Heap->Arenas))
    {
        Entry = RemoveTailList(&Heap->Arenas);
        Arena = CONTAINING_RECORD(Entry, PFS_VA_ARENA, Link);
        Heap->ReservedPages -= Arena->Map.SizeOfBitMap;
        VirtualFree(Arena->Base, 0, MEM_RELEASE);
        HeapFree(GetProcessHeap(), 0, Arena);
    }

    DeleteCriticalSection(&Heap->ArenaLock);
}
