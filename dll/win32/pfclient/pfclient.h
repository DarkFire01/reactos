/*
 * PROJECT:     ReactOS Prefetch client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Offerable heap definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/psfuncs.h>

/* Blocks at least this big get their own pages so they can be offered */
#define PFS_PAGED_BLOCK_MIN     0x4000

/* Pages are reserved from the system in runs of this many bytes */
#define PFS_ARENA_RESERVE       0x200000

/* Number of hash chains for tracked blocks */
#define PFS_TRACK_BUCKETS       1024

/* A reserved address run that page sized blocks are cut from */
typedef struct _PFS_VA_ARENA
{
    LIST_ENTRY Link;
    RTL_BITMAP Map;
    PUCHAR Base;
    ULONG Hint;
    ULONG Bits[ANYSIZE_ARRAY];
} PFS_VA_ARENA, *PPFS_VA_ARENA;

/* One live block, so frees and offers can be checked against what was handed out */
typedef struct _PFS_TRACK_ENTRY
{
    struct _PFS_TRACK_ENTRY *Next;
    PVOID Address;
    SIZE_T Size;
} PFS_TRACK_ENTRY, *PPFS_TRACK_ENTRY;

/* Caller owned heap state, callers reserve 0x70 bytes for it on 64 bit */
typedef struct _PFS_OFFERABLE_HEAP
{
    LIST_ENTRY Arenas;
    CRITICAL_SECTION ArenaLock;
    ULONG ReservedPages;
    ULONG PageLimit;
    ULONG PageShift;
    ULONG ArenaPages;
    HANDLE Heap;
    volatile LONG64 LiveBlocks;
    ULONG TrackedCount;
    ULONG BucketCount;
    PPFS_TRACK_ENTRY *Buckets;
    RTL_SRWLOCK TrackLock;
} PFS_OFFERABLE_HEAP, *PPFS_OFFERABLE_HEAP;

#ifdef _WIN64
C_ASSERT(sizeof(PFS_OFFERABLE_HEAP) == 0x70);
#endif

DECLSPEC_NORETURN
VOID
PfspRaiseCorruption(VOID);

VOID
PfspVaInitialize(
    _Out_ PPFS_OFFERABLE_HEAP Heap,
    _In_ SIZE_T Granularity,
    _In_ SIZE_T ReserveSize);

PVOID
PfspVaAllocate(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _In_ SIZE_T Size);

VOID
PfspVaFree(
    _Inout_ PPFS_OFFERABLE_HEAP Heap,
    _In_ PVOID Address,
    _In_ SIZE_T Size);

VOID
PfspVaCleanup(
    _Inout_ PPFS_OFFERABLE_HEAP Heap);

VOID
PfspOfferPages(
    _In_ PVOID Address,
    _In_ SIZE_T Size,
    _In_ ULONG Priority);

BOOL
PfspReclaimPages(
    _In_ PVOID Address,
    _In_ SIZE_T Size);
