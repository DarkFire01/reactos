/*
 * PROJECT:     ReactOS Prefetch client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Offerable heap, blocks whose pages can be handed back under memory pressure
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pfclient.h"

/* FUNCTIONS *****************************************************************/

DECLSPEC_NORETURN
VOID
PfspRaiseCorruption(VOID)
{
    EXCEPTION_RECORD Record;

    RtlZeroMemory(&Record, sizeof(Record));
    Record.ExceptionCode = STATUS_ASSERTION_FAILURE;
    Record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    RtlRaiseException(&Record);

    /* A noncontinuable exception never returns */
    for (;;);
}

static
ULONG
PfspBucketOf(
    _In_ PPFS_OFFERABLE_HEAP Heap,
    _In_ PVOID Address)
{
    ULONG_PTR Key = (ULONG_PTR)Address;

    Key ^= Key >> 17;
    Key *= 0x9E3779B1;
    return (ULONG)(Key ^ (Key >> 13)) & (Heap->BucketCount - 1);
}

/* Looks a block up, crashing the process when it was never handed out or its size is wrong */
static
PPFS_TRACK_ENTRY
PfspFindBlock(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _In_ PVOID Address,
    _In_ SIZE_T Size,
    _In_ BOOLEAN Unlink)
{
    PPFS_TRACK_ENTRY *Link;
    PPFS_TRACK_ENTRY Found = NULL;

    if (Unlink)
        RtlAcquireSRWLockExclusive(&Heap->TrackLock);
    else
        RtlAcquireSRWLockShared(&Heap->TrackLock);

    if (Heap->BucketCount && (!Unlink || Heap->TrackedCount))
    {
        for (Link = &Heap->Buckets[PfspBucketOf(Heap, Address)]; *Link; Link = &(*Link)->Next)
        {
            if ((*Link)->Address != Address)
                continue;

            Found = *Link;
            if (Unlink)
            {
                *Link = Found->Next;
                Heap->TrackedCount -= 1;
            }
            break;
        }
    }

    if (Unlink)
        RtlReleaseSRWLockExclusive(&Heap->TrackLock);
    else
        RtlReleaseSRWLockShared(&Heap->TrackLock);

    if (!Found || Found->Size != Size)
        PfspRaiseCorruption();

    return Found;
}

static
BOOLEAN
PfspTrackBlock(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    PPFS_TRACK_ENTRY Entry;
    ULONG Bucket;

    Entry = HeapAlloc(Heap->Heap, 0, sizeof(*Entry));
    if (!Entry)
        return FALSE;

    Entry->Address = Address;
    Entry->Size = Size;

    RtlAcquireSRWLockExclusive(&Heap->TrackLock);
    Bucket = PfspBucketOf(Heap, Address);
    Entry->Next = Heap->Buckets[Bucket];
    Heap->Buckets[Bucket] = Entry;
    Heap->TrackedCount++;
    RtlReleaseSRWLockExclusive(&Heap->TrackLock);

    return TRUE;
}

static
SIZE_T
PfspPagedSize(
    _In_ SIZE_T Size)
{
    return (Size + PAGE_SIZE - 1) & ~((SIZE_T)PAGE_SIZE - 1);
}

/**
 * @brief Prepares caller supplied heap state. PfsOfferableHeapStart must run before any allocation.
 */
VOID
WINAPI
PfsOfferableHeapInitialize(
    _Out_ PVOID HeapState)
{
    PPFS_OFFERABLE_HEAP Heap = HeapState;

    RtlZeroMemory(Heap, sizeof(*Heap));
    PfspVaInitialize(Heap, PAGE_SIZE, PFS_ARENA_RESERVE);
    Heap->TrackedCount = 0;
    Heap->BucketCount = 0;
    Heap->Buckets = NULL;
    RtlInitializeSRWLock(&Heap->TrackLock);
}

/**
 * @brief Creates the private heap and the block table.
 * @return ERROR_SUCCESS or a Win32 error code.
 */
DWORD
WINAPI
PfsOfferableHeapStart(
    _Inout_ PVOID HeapState)
{
    PPFS_OFFERABLE_HEAP Heap = HeapState;
    PPFS_TRACK_ENTRY *Buckets;

    Heap->Heap = HeapCreate(0, 0, 0);
    if (!Heap->Heap)
        return GetLastError();

    Buckets = HeapAlloc(Heap->Heap, HEAP_ZERO_MEMORY, PFS_TRACK_BUCKETS * sizeof(*Buckets));
    if (!Buckets)
        return ERROR_NOT_ENOUGH_MEMORY;

    Heap->Buckets = Buckets;
    Heap->BucketCount = PFS_TRACK_BUCKETS;
    return ERROR_SUCCESS;
}

PVOID
WINAPI
PfsOfferableHeapAlloc(
    _Inout_ PVOID HeapState,
    _In_ SIZE_T Size)
{
    PPFS_OFFERABLE_HEAP Heap = HeapState;
    SIZE_T Paged;
    PVOID Block;

    if (Size < PFS_PAGED_BLOCK_MIN)
    {
        Block = HeapAlloc(Heap->Heap, 0, Size);
        if (!Block)
            return NULL;

        if (!PfspTrackBlock(Heap, Block, Size))
        {
            HeapFree(Heap->Heap, 0, Block);
            return NULL;
        }

        InterlockedIncrement64(&Heap->LiveBlocks);
        return Block;
    }

    Paged = PfspPagedSize(Size);
    if (Paged < Size)
        return NULL;

    Block = PfspVaAllocate(Heap, Paged);
    if (!Block)
        return NULL;

    if (!VirtualAlloc(Block, Paged, MEM_COMMIT, PAGE_READWRITE))
    {
        PfspVaFree(Heap, Block, Paged);
        return NULL;
    }

    if (!PfspTrackBlock(Heap, Block, Size))
    {
        VirtualFree(Block, Paged, MEM_DECOMMIT);
        PfspVaFree(Heap, Block, Paged);
        return NULL;
    }

    InterlockedIncrement64(&Heap->LiveBlocks);
    return Block;
}

VOID
WINAPI
PfsOfferableHeapFree(
    _Inout_ PVOID HeapState,
    _In_ PVOID Block,
    _In_ SIZE_T Size)
{
    PPFS_OFFERABLE_HEAP Heap = HeapState;
    PPFS_TRACK_ENTRY Entry;
    SIZE_T Paged;

    if (!Heap->LiveBlocks)
        PfspRaiseCorruption();

    Entry = PfspFindBlock(Heap, Block, Size, TRUE);
    HeapFree(Heap->Heap, 0, Entry);

    if (Size < PFS_PAGED_BLOCK_MIN)
    {
        HeapFree(Heap->Heap, 0, Block);
    }
    else
    {
        Paged = PfspPagedSize(Size);
        VirtualFree(Block, Paged, MEM_DECOMMIT);
        PfspVaFree(Heap, Block, Paged);
    }

    InterlockedDecrement64(&Heap->LiveBlocks);
}

/**
 * @brief Lets the system discard a block's pages. Small blocks share pages and are left alone.
 */
VOID
WINAPI
PfsOfferableHeapOffer(
    _Inout_ PVOID HeapState,
    _In_ PVOID Block,
    _In_ SIZE_T Size,
    _In_ ULONG Priority)
{
    PfspFindBlock(HeapState, Block, Size, FALSE);

    if (Size >= PFS_PAGED_BLOCK_MIN)
        PfspOfferPages(Block, PfspPagedSize(Size), Priority);
}

/**
 * @brief Takes an offered block back.
 * @return TRUE when the contents survived, FALSE when the pages were discarded.
 */
BOOL
WINAPI
PfsOfferableHeapReclaim(
    _Inout_ PVOID HeapState,
    _In_ PVOID Block,
    _In_ SIZE_T Size)
{
    PfspFindBlock(HeapState, Block, Size, FALSE);

    if (Size < PFS_PAGED_BLOCK_MIN)
        return TRUE;

    return PfspReclaimPages(Block, PfspPagedSize(Size));
}

VOID
WINAPI
PfsOfferableHeapCleanup(
    _Inout_ PVOID HeapState)
{
    PPFS_OFFERABLE_HEAP Heap = HeapState;

    if (Heap->LiveBlocks)
        PfspRaiseCorruption();

    if (Heap->Buckets)
        HeapFree(Heap->Heap, 0, Heap->Buckets);

    PfspVaCleanup(Heap);

    if (Heap->Heap)
        HeapDestroy(Heap->Heap);
}
