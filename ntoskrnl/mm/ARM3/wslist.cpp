/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD-3-Clause (https://spdx.org/licenses/BSD-3-Clause)
 * FILE:            ntoskrnl/mm/ARM3/wslist.cpp
 * PURPOSE:         Working set list management
 * PROGRAMMERS:     Jérôme Gardou
 *                  Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/
#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include "miarm.h"

/* GLOBALS ********************************************************************/
PMMWSL MmWorkingSetList;
KEVENT MmWorkingSetManagerEvent;

/* A free entry keeps the index of the next free one, shifted past the valid bit */
#define MI_WSLE_FREE_END ((ULONG)MAXLONG)

/* Entries not accessed for this many passes get trimmed */
#define MI_WSLE_TRIM_AGE        3
#define MI_WSLE_TRIM_AGE_HARD   1

/* Pages kept available above the Cc write throttle */
#define MI_WS_THROTTLE_MARGIN   256

/* LOCAL FUNCTIONS ************************************************************/

static MMPTE GetPteTemplateForWsList(PMMWSL WsList)
{
    return (WsList == MmSystemCacheWorkingSetList) ? ValidKernelPte : ValidKernelPteLocal;
}

static ULONG GetNextPageColorForWsList(PMMWSL WsList)
{
    return (WsList == MmSystemCacheWorkingSetList) ? MI_GET_NEXT_COLOR() : MI_GET_NEXT_PROCESS_COLOR(PsGetCurrentProcess());
}

static ULONG GetEntriesPerPage()
{
    return PAGE_SIZE / sizeof(MMWSLE);
}

/* Shared PFNs can name several mappings, each with its own working set entry. */
static
ULONG
WsleHashSlot(
    _In_ PVOID Address,
    _In_ ULONG Mask)
{
    ULONG_PTR Page = reinterpret_cast<ULONG_PTR>(Address) >> PAGE_SHIFT;
    ULONG Hash = static_cast<ULONG>(Page ^ (Page >> 16));
    Hash *= 0x9e3779b9u;
    return (Hash ^ (Hash >> 16)) & Mask;
}

static
PMMWSLE_HASH
FindWsleSlot(
    _In_ PMMWSL WsList,
    _In_ PVOID Address)
{
    ULONG Mask = WsList->HashTableSize - 1;
    ULONG Slot = WsleHashSlot(Address, Mask);
    PMMWSLE_HASH Table = WsList->HashTable;

    while (Table[Slot].Index != ULONG_MAX && Table[Slot].Key != Address)
        Slot = (Slot + 1) & Mask;

    return &Table[Slot];
}

static
VOID
IndexSharedWsle(
    _Inout_ PMMWSL WsList,
    _In_ ULONG Index)
{
    MMWSLE& Entry = WsList->Wsle[Index];
    PVOID Address = PAGE_ALIGN(Entry.u1.VirtualAddress);
    PMMWSLE_HASH Slot = FindWsleSlot(WsList, Address);
    ASSERT(Slot->Index == ULONG_MAX);
    Slot->Key = Address;
    Slot->Index = Index;
    Entry.u1.e1.Hashed = 1;
}

/* Grow only on insertion, before taking the PFN lock. */
static
VOID
GrowWsleHash(
    _Inout_ PMMWSL WsList)
{
    PMMWSLE_HASH OldTable = WsList->HashTable;
    ULONG OldSize = WsList->HashTableSize;
    ULONG Size = OldSize ? OldSize : PAGE_SIZE / sizeof(*OldTable);

    while (WsList->NonDirectCount >= Size - Size / 4)
    {
        if (Size > ULONG_MAX / (2 * sizeof(*OldTable)))
            return;
        Size *= 2;
    }

    SIZE_T Bytes = Size * sizeof(*OldTable);
    PMMWSLE_HASH Table = static_cast<PMMWSLE_HASH>(ExAllocatePoolWithTag(NonPagedPool, Bytes, 'hWsM'));
    if (!Table)
        return;

    RtlFillMemory(Table, Bytes, 0xff);
    WsList->HashTable = Table;
    WsList->HashTableSize = Size;

    if (OldTable)
    {
        for (ULONG Slot = 0; Slot < OldSize; Slot++)
        {
            if (OldTable[Slot].Index != ULONG_MAX)
                IndexSharedWsle(WsList, OldTable[Slot].Index);
        }
        ExFreePoolWithTag(OldTable, 'hWsM');
    }
    else if (WsList->NonDirectCount)
    {
        for (ULONG Index = WsList->FirstDynamic; Index < WsList->LastEntry; Index++)
        {
            const MMWSLENTRY& Entry = WsList->Wsle[Index].u1.e1;
            if (Entry.Valid && !Entry.Direct)
                IndexSharedWsle(WsList, Index);
        }
    }
}

static
VOID
RemoveSharedWsle(
    _Inout_ PMMWSL WsList,
    _In_ ULONG Index)
{
    ASSERT(WsList->NonDirectCount != 0);
    WsList->NonDirectCount -= 1;
    PMMWSLE_HASH Table = WsList->HashTable;
    if (!Table)
        return;

    PVOID Address = PAGE_ALIGN(WsList->Wsle[Index].u1.VirtualAddress);
    PMMWSLE_HASH Slot = FindWsleSlot(WsList, Address);
    ASSERT(Slot->Index == Index);

    /* Close the gap so a lookup can still stop at the first empty slot. */
    ULONG Mask = WsList->HashTableSize - 1;
    ULONG Gap = static_cast<ULONG>(Slot - Table);
    ULONG Next = (Gap + 1) & Mask;
    while (Table[Next].Index != ULONG_MAX)
    {
        ULONG Start = WsleHashSlot(Table[Next].Key, Mask);
        if (((Gap - Start) & Mask) < ((Next - Start) & Mask))
        {
            Table[Gap] = Table[Next];
            Gap = Next;
        }
        Next = (Next + 1) & Mask;
    }
    Table[Gap].Index = ULONG_MAX;
}

static
VOID
PrepareWsleHash(
    _Inout_ PMMWSL WsList)
{
    ULONG Size = WsList->HashTableSize;
    if (!Size)
    {
        /* Throttle retries under memory pressure. */
        if ((WsList->NonDirectCount % 256) == 0)
            GrowWsleHash(WsList);
        return;
    }

    if (WsList->NonDirectCount < Size - Size / 4)
        return;

    GrowWsleHash(WsList);
    if (WsList->HashTableSize != Size)
        return;

    /* Keep a complete index or fall back to the list. */
    for (ULONG Slot = 0; Slot < Size; Slot++)
    {
        ULONG Index = WsList->HashTable[Slot].Index;
        if (Index != ULONG_MAX)
            WsList->Wsle[Index].u1.e1.Hashed = 0;
    }
    ExFreePoolWithTag(WsList->HashTable, 'hWsM');
    WsList->HashTable = NULL;
    WsList->HashTableSize = 0;
}

/**
 * @brief Pushes an entry on the free chain.
 */
static void FreeWsleIndex(PMMWSL WsList, ULONG Index)
{
    ASSERT(Index >= WsList->FirstDynamic);
    ASSERT(Index < WsList->LastEntry);

    const MMWSLENTRY& Entry = WsList->Wsle[Index].u1.e1;
    if (Entry.Valid && !Entry.Direct)
        RemoveSharedWsle(WsList, Index);

    ULONG Next = (WsList->FirstFree == ULONG_MAX) ? MI_WSLE_FREE_END : WsList->FirstFree;
    WsList->Wsle[Index].u1.Long = (ULONG_PTR)Next << 1;
    WsList->FirstFree = Index;
}

/**
 * @brief Maps one more page of entries at the end of the list.
 * @return FALSE if no page could be had.
 */
static bool GrowWsList(PMMWSL WsList)
{
    PVOID Address = &WsList->Wsle[WsList->LastInitializedWsle];
    PMMPTE PointerPte = MiAddressToPte(Address);
    PMMPDE PointerPde = MiAddressToPde(Address);

    /* The list lives in hyperspace, it cannot run into the next region */
    if ((ULONG_PTR)Address >= HYPER_SPACE_END)
        return false;

#if (_MI_PAGING_LEVELS >= 3)
    /* Only the first page directory of hyperspace is made with the process */
    if (MiAddressToPpe(Address)->u.Hard.Valid == 0)
        return false;
#endif

    MMPTE TempPte = GetPteTemplateForWsList(WsList);
    {
        ntoskrnl::MiPfnLockGuard PfnLock;

        /* Past the page table made with the process, the entries need one of their own; touching
           the PTE before it exists would fault while the working set lock is held */
        if (PointerPde->u.Hard.Valid == 0)
        {
            PFN_NUMBER PageTable = MiRemoveZeroPage(GetNextPageColorForWsList(WsList));
            if (PageTable == 0)
                return false;

            MMPTE TempPde = TempPte;
            TempPde.u.Hard.PageFrameNumber = PageTable;
            MiInitializePfnAndMakePteValid(PageTable, PointerPde, TempPde);
        }
        ASSERT(PointerPte->u.Hard.Valid == 0);

        PFN_NUMBER Page = MiRemoveAnyPage(GetNextPageColorForWsList(WsList));
        if (Page == 0)
            return false;

        TempPte.u.Hard.PageFrameNumber = Page;
        MiInitializePfnAndMakePteValid(Page, PointerPte, TempPte);
    }

    WsList->LastInitializedWsle += GetEntriesPerPage();
    return true;
}

static ULONG GetFreeWsleIndex(PMMWSL WsList)
{
    ULONG Index;

    if (WsList->FirstFree != ULONG_MAX)
    {
        Index = WsList->FirstFree;
        ASSERT(Index < WsList->LastEntry);
        ASSERT(WsList->Wsle[Index].u1.e1.Valid == 0);

        ULONG Next = (ULONG)(WsList->Wsle[Index].u1.Long >> 1);
        WsList->FirstFree = (Next == MI_WSLE_FREE_END) ? ULONG_MAX : Next;
    }
    else
    {
        Index = WsList->LastEntry;
        if ((Index >= WsList->LastInitializedWsle) && !GrowWsList(WsList))
            return ULONG_MAX;

        WsList->LastEntry++;
    }

    WsList->Wsle[Index].u1.Long = 0;
    return Index;
}

/**
 * @brief Gives back the tail of the list and the pages behind it.
 * @remarks The working set lock must be held, the PFN lock must not.
 */
static void ShrinkWsList(PMMWSL WsList)
{
    PMMWSLE Wsle = WsList->Wsle;
    ULONG LastEntry = WsList->LastEntry;

    while ((LastEntry > WsList->FirstDynamic) && (Wsle[LastEntry - 1].u1.e1.Valid == 0))
        LastEntry--;

    if (LastEntry != WsList->LastEntry)
    {
        WsList->LastEntry = LastEntry;

        /* Chain the remaining holes again, lowest index first */
        WsList->FirstFree = ULONG_MAX;
        for (ULONG Index = LastEntry; Index-- > WsList->FirstDynamic;)
        {
            if (Wsle[Index].u1.e1.Valid == 0)
                FreeWsleIndex(WsList, Index);
        }
    }

    /* Keep one spare page of entries */
    while ((WsList->LastInitializedWsle - WsList->LastEntry) > GetEntriesPerPage())
    {
        PMMPTE PointerPte = MiAddressToPte(Wsle + WsList->LastInitializedWsle - 1);

        /* We must not free ourself! */
        ASSERT(MiPteToAddress(PointerPte) != WsList);

        PFN_NUMBER Page = PFN_FROM_PTE(PointerPte);
        {
            ntoskrnl::MiPfnLockGuard PfnLock;

            PMMPFN Pfn = MiGetPfnEntry(Page);
            MI_SET_PFN_DELETED(Pfn);
            MiDecrementShareCount(MiGetPfnEntry(Pfn->u4.PteFrame), Pfn->u4.PteFrame);
            MiDecrementShareCount(Pfn, Page);
        }

        PointerPte->u.Long = 0;
        KeInvalidateTlbEntry(MiPteToAddress(PointerPte));

        /* The first entry of a page table can only be the list's, so a table starting with it held list pages alone */
        if (MiIsPteOnPdeBoundary(PointerPte))
        {
            PMMPDE PointerPde = MiAddressToPde(MiPteToAddress(PointerPte));
            PFN_NUMBER PageTable = PFN_FROM_PDE(PointerPde);

            ntoskrnl::MiPfnLockGuard PfnLock;

            PointerPde->u.Long = 0;
            KeInvalidateTlbEntry(PointerPte);

            PMMPFN PageTablePfn = MiGetPfnEntry(PageTable);
            MI_SET_PFN_DELETED(PageTablePfn);
            MiDecrementShareCount(MiGetPfnEntry(PageTablePfn->u4.PteFrame), PageTablePfn->u4.PteFrame);
            MiDecrementShareCount(PageTablePfn, PageTable);
        }
        WsList->LastInitializedWsle -= GetEntriesPerPage();
    }
}

static
bool
WsleMatches(
    _In_ PMMWSL WsList,
    _In_ ULONG Index,
    _In_ PVOID Address,
    _In_ bool Direct)
{
    if ((Index < WsList->FirstDynamic) || (Index >= WsList->LastEntry))
        return false;

    const MMWSLENTRY& Entry = WsList->Wsle[Index].u1.e1;
    return Entry.Valid && (Entry.Direct == Direct) &&
           (Entry.VirtualPageNumber == (reinterpret_cast<ULONG_PTR>(Address) >> PAGE_SHIFT));
}

/**
 * @brief Checks the PFN hint before searching the working set by address.
 */
static
ULONG
FindWsleIndex(
    _In_ PMMWSL WsList,
    _In_ PVOID Address,
    _In_ PMMPFN Pfn,
    _In_ bool Direct)
{
    ULONG Hint = Pfn->u1.WsIndex;
    if (WsleMatches(WsList, Hint, Address, Direct))
        return Hint;

    if (!Direct)
    {
        if (!WsList->NonDirectCount)
            return ULONG_MAX;
        if (WsList->HashTable)
            return FindWsleSlot(WsList, PAGE_ALIGN(Address))->Index;
    }

    for (ULONG Index = WsList->FirstDynamic; Index < WsList->LastEntry; Index++)
    {
        if (WsleMatches(WsList, Index, Address, Direct))
            return Index;
    }

    return ULONG_MAX;
}

/**
 * @brief Fills a free entry and counts it in the working set.
 */
static void SetWsle(PMMSUPPORT Vm, ULONG Index, PVOID Address, ULONG Protection, bool Direct)
{
    MMWSLENTRY& NewWsle = Vm->VmWorkingSetList->Wsle[Index].u1.e1;
    NewWsle.VirtualPageNumber = reinterpret_cast<ULONG_PTR>(Address) >> PAGE_SHIFT;
    NewWsle.Protection = Protection;
    NewWsle.Direct = Direct;
    NewWsle.Hashed = 0;
    NewWsle.LockedInMemory = 0;
    NewWsle.LockedInWs = 0;
    NewWsle.Age = 0;
    NewWsle.Valid = 1;

    Vm->WorkingSetSize++;
    if (Vm->WorkingSetSize > Vm->PeakWorkingSetSize)
        Vm->PeakWorkingSetSize = Vm->WorkingSetSize;
}

static
VOID
RemoveFromWsList(
    _Inout_ PMMWSL WsList,
    _In_ PVOID Address)
{
    /* Make sure that we are holding the right locks. */
    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    PMMPTE PointerPte = MiAddressToPte(Address);

    /* Make sure we are removing a paged-in address */
    ASSERT(PointerPte->u.Hard.Valid == 1);
    PMMPFN Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
    ASSERT(Pfn1->u3.e1.PageLocation == ActiveAndValid);

    ASSERT(Pfn1->u3.e1.PrototypePte == 0);

    ULONG Index = FindWsleIndex(WsList, Address, Pfn1, true);
    if (Index == ULONG_MAX)
        KeBugCheckEx(MEMORY_MANAGEMENT, 0x41284, (ULONG_PTR)Address, Pfn1->u1.WsIndex, (ULONG_PTR)WsList);

    FreeWsleIndex(WsList, Index);
    Pfn1->u1.WsIndex = 0;
}

/**
 * @brief Moves pages that were not used lately out of a working set.
 *
 * @param[in] Vm
 * Working set to trim, locked exclusively.
 *
 * @param[in] TrimAge
 * Number of passes an entry must have gone unaccessed.
 *
 * @param[in] Target
 * Maximum number of pages to trim.
 *
 * @return Number of pages trimmed.
 */
static
ULONG
TrimWsList(PMMSUPPORT Vm, ULONG TrimAge, ULONG Target)
{
    PMMWSL WsList = Vm->VmWorkingSetList;

    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    ULONG Ret = 0;

    /* Walk the array */
    for (ULONG i = WsList->FirstDynamic; (i < WsList->LastEntry) && (Ret < Target); i++)
    {
        MMWSLE& Entry = WsList->Wsle[i];
        if (!Entry.u1.e1.Valid)
            continue;

        PVOID VirtualAddress = PAGE_ALIGN(Entry.u1.VirtualAddress);
        PMMPTE PointerPte = MiAddressToPte(VirtualAddress);

        /* This must be valid */
        ASSERT(PointerPte->u.Hard.Valid);

        /* If the PTE was accessed, simply reset and that's the end of it */
        if (PointerPte->u.Hard.Accessed)
        {
            Entry.u1.e1.Age = 0;
            PointerPte->u.Hard.Accessed = 0;
            KeInvalidateTlbEntry(VirtualAddress);
            continue;
        }

        /* If the entry is not so old, just age it */
        if (Entry.u1.e1.Age < TrimAge)
        {
            Entry.u1.e1.Age++;
            continue;
        }

        /* Page tables are never trimmed */
        if (MI_IS_PAGE_TABLE_ADDRESS(VirtualAddress))
            continue;

        PFN_NUMBER Page = PFN_FROM_PTE(PointerPte);
        PMMPFN Pfn = MiGetPfnEntry(Page);

        /* Pages locked by VirtualLock stay */
        if (Pfn->Wsle.u1.e1.LockedInMemory || Pfn->Wsle.u1.e1.LockedInWs)
            continue;

        /* A shared page goes back to its prototype PTE, the PTE keeps the protection of this mapping */
        if (Pfn->u3.e1.PrototypePte)
        {
            ASSERT(Entry.u1.e1.Direct == 0);

            MMPTE TempPte = PrototypePte;
            TempPte.u.Soft.Protection = Entry.u1.e1.Protection;

            FreeWsleIndex(WsList, i);
            Vm->WorkingSetSize--;

            ntoskrnl::MiPfnLockGuard PfnLock;

            MMPTE OldPte = *PointerPte;
            PFN_NUMBER PageTable = MiPteToPde(PointerPte)->u.Hard.PageFrameNumber;
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
            KeInvalidateTlbEntry(VirtualAddress);

            if (MI_IS_PAGE_DIRTY(&OldPte))
                Pfn->u3.e1.Modified = 1;

            MiDecrementShareCount(MiGetPfnEntry(PageTable), PageTable);
            MiDecrementShareCount(Pfn, Page);

            Ret++;
            continue;
        }

        MiRemoveFromWorkingSetList(Vm, VirtualAddress);

        {
            ntoskrnl::MiPfnLockGuard PfnLock;

            /* The PFN has the current protection, the entry may be stale */
            MMPTE OldPte = *PointerPte;
            MI_MAKE_TRANSITION_PTE(PointerPte, Page, Pfn->OriginalPte.u.Soft.Protection);
            KeInvalidateTlbEntry(VirtualAddress);

            /* Dirtify the page, if needed */
            if (MI_IS_PAGE_DIRTY(&OldPte))
                Pfn->u3.e1.Modified = 1;

            /* Drop the share count. This will take care of putting it in the standby or modified list. */
            MiDecrementShareCount(Pfn, Page);
        }

        Ret++;
    }

    return Ret;
}

/**
 * @brief Counts the working sets that can be trimmed.
 * @remarks The expansion lock must be held.
 */
static
ULONG
CountExpansionList()
{
    ULONG Count = 0;

    for (PLIST_ENTRY Entry = MmWorkingSetExpansionHead.Flink;
         Entry != &MmWorkingSetExpansionHead;
         Entry = Entry->Flink)
    {
        Count++;
    }

    return Count;
}

/* GLOBAL FUNCTIONS ***********************************************************/
extern "C"
{

_Use_decl_annotations_
VOID
NTAPI
MiInsertInWorkingSetList(
    _Inout_ PMMSUPPORT Vm,
    _In_ PVOID Address,
    _In_ ULONG Protection)
{
    PMMWSL WsList = Vm->VmWorkingSetList;

    /* Make sure that we are holding the WS lock. */
    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    PMMPTE PointerPte = MiAddressToPte(Address);

    /* Make sure we are adding a paged-in address */
    ASSERT(PointerPte->u.Hard.Valid == 1);
    PMMPFN Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
    ASSERT(Pfn1->u3.e1.PageLocation == ActiveAndValid);

    /* Shared pages not supported yet */
    ASSERT(Pfn1->u1.WsIndex == 0);
    ASSERT(Pfn1->u3.e1.PrototypePte == 0);

    /* Without an entry the page just cannot be trimmed */
    ULONG Index = GetFreeWsleIndex(WsList);
    if (Index == ULONG_MAX)
        return;

    Pfn1->u1.WsIndex = Index;
    SetWsle(Vm, Index, Address, Protection, true);
}

_Use_decl_annotations_
VOID
NTAPI
MiRemoveFromWorkingSetList(
    _Inout_ PMMSUPPORT Vm,
    _In_ PVOID Address)
{
    RemoveFromWsList(Vm->VmWorkingSetList, Address);

    ASSERT(Vm->WorkingSetSize != 0);
    Vm->WorkingSetSize--;
}

/**
 * @brief Adds a valid user page to the current process working set.
 *
 * @param[in] Address
 * Faulting address.
 *
 * @param[in] Protection
 * Protection the fault mapped a shared page with, private pages keep theirs in the PFN.
 *
 * @remarks The process working set lock must be held exclusively and the PFN lock must not be.
 */
VOID
NTAPI
MiAddValidPageToWorkingSet(
    _In_ PVOID Address,
    _In_ ULONG Protection)
{
    PEPROCESS Process = PsGetCurrentProcess();

    if (Address > MM_HIGHEST_USER_ADDRESS)
        return;

    /* Hand built processes share a list that is not set up for this */
    if (Process->Vm.WorkingSetExpansionLinks.Flink == NULL)
        return;

    PMMPTE PointerPte = MiAddressToPte(Address);
    if (MiAddressToPde(Address)->u.Hard.Valid == 0 || PointerPte->u.Hard.Valid == 0)
        return;

    PMMPFN Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
    if ((Pfn1 == NULL) ||
        (Pfn1->u3.e1.PageLocation != ActiveAndValid))
    {
        return;
    }

    /* A shared page has no room for our index, its entry is found by address */
    if (Pfn1->u3.e1.PrototypePte == 1)
    {
        PMMWSL WsList = Process->Vm.VmWorkingSetList;

        /* Without the protection of the mapping it could not be trimmed */
        if ((Protection == MM_ZERO_ACCESS) ||
            (FindWsleIndex(WsList, Address, Pfn1, false) != ULONG_MAX))
            return;

        ULONG Index = GetFreeWsleIndex(WsList);
        if (Index != ULONG_MAX)
        {
            PrepareWsleHash(WsList);
            SetWsle(&Process->Vm, Index, PAGE_ALIGN(Address), Protection, false);
            if (WsList->HashTable)
                IndexSharedWsle(WsList, Index);
            WsList->NonDirectCount++;
        }
        return;
    }

    if ((Pfn1->u1.WsIndex != 0) ||
        ((PMMPTE)((ULONG_PTR)Pfn1->PteAddress & ~1) != PointerPte))
    {
        return;
    }

    MiInsertInWorkingSetList(&Process->Vm, PAGE_ALIGN(Address), (ULONG)Pfn1->OriginalPte.u.Soft.Protection);
}

/**
 * @brief Takes a shared page out of the current process working set.
 *
 * @param[in] Address
 * Address the page is mapped at.
 *
 * @param[in] Pfn
 * The shared page.
 *
 * @remarks The process working set lock must be held exclusively.
 */
VOID
NTAPI
MiRemoveSharedPageFromWorkingSet(
    _In_ PVOID Address,
    _In_ PMMPFN Pfn)
{
    PEPROCESS Process = PsGetCurrentProcess();

    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    /* A dying process throws its whole list away */
    if ((Address > MM_HIGHEST_USER_ADDRESS) ||
        (Process->Vm.WorkingSetExpansionLinks.Flink == NULL) ||
        Process->VmDeleted)
    {
        return;
    }

    PMMWSL WsList = Process->Vm.VmWorkingSetList;
    ULONG Index = FindWsleIndex(WsList, Address, Pfn, false);
    if (Index == ULONG_MAX)
        return;

    FreeWsleIndex(WsList, Index);

    ASSERT(Process->Vm.WorkingSetSize != 0);
    Process->Vm.WorkingSetSize--;
}

_Use_decl_annotations_
VOID
NTAPI
MiInitializeWorkingSetList(_Inout_ PMMSUPPORT WorkingSet)
{
    PMMWSL WsList = WorkingSet->VmWorkingSetList;

    /* Initialize some fields */
    WsList->FirstFree = ULONG_MAX;
    WsList->Wsle = reinterpret_cast<PMMWSLE>(WsList + 1);
    WsList->LastEntry = 0;
    WsList->FirstDynamic = 0;
    WsList->NonDirectCount = 0;
    WsList->HashTable = NULL;
    WsList->HashTableSize = 0;
    /* The first page is already allocated */
    WsList->LastInitializedWsle = (PAGE_SIZE - sizeof(*WsList)) / sizeof(MMWSLE);

    /* Insert the address we already know: our PDE base and the Working Set List */
    if (MI_IS_PROCESS_WORKING_SET(WorkingSet))
    {
        ASSERT(WorkingSet->VmWorkingSetList == MmWorkingSetList);
#if _MI_PAGING_LEVELS == 4
        MiInsertInWorkingSetList(WorkingSet, (PVOID)PXE_BASE, 0U);
#elif _MI_PAGING_LEVELS == 3
        MiInsertInWorkingSetList(WorkingSet, (PVOID)PPE_BASE, 0U);
#elif _MI_PAGING_LEVELS == 2
        MiInsertInWorkingSetList(WorkingSet, (PVOID)PDE_BASE, 0U);
#endif
    }

#if _MI_PAGING_LEVELS == 4
    MiInsertInWorkingSetList(WorkingSet, MiAddressToPpe(WorkingSet->VmWorkingSetList), 0UL);
#endif
#if _MI_PAGING_LEVELS >= 3
    MiInsertInWorkingSetList(WorkingSet, MiAddressToPde(WorkingSet->VmWorkingSetList), 0UL);
#endif
    MiInsertInWorkingSetList(WorkingSet, (PVOID)MiAddressToPte(WorkingSet->VmWorkingSetList), 0UL);
    MiInsertInWorkingSetList(WorkingSet, (PVOID)WorkingSet->VmWorkingSetList, 0UL);

    /* From now on, every added page can be trimmed at any time */
    WsList->FirstDynamic = WsList->LastEntry;

    /* We can add this to our list */
    ExInterlockedInsertTailList(&MmWorkingSetExpansionHead, &WorkingSet->WorkingSetExpansionLinks, &MmExpansionLock);
}

/**
 * @brief Gives back the working set list pages that are no longer needed.
 * @remarks The process working set lock must be held exclusively.
 */
VOID
NTAPI
MiShrinkWorkingSetList(
    _Inout_ PMMSUPPORT WorkingSet)
{
    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    PMMWSL WsList = WorkingSet->VmWorkingSetList;
    if (WsList == NULL)
        return;

    /* Teardown retires private and shared entries after the address space is gone. */
    if (MI_IS_PROCESS_WORKING_SET(WorkingSet) && CONTAINING_RECORD(WorkingSet, EPROCESS, Vm)->VmDeleted)
    {
        if (WsList->HashTable)
            ExFreePoolWithTag(WsList->HashTable, 'hWsM');
        WsList->HashTable = NULL;
        WsList->HashTableSize = 0;
        WsList->NonDirectCount = 0;

        for (ULONG Index = WsList->FirstDynamic; Index < WsList->LastEntry; Index++)
        {
            if (WsList->Wsle[Index].u1.e1.Valid)
            {
                WsList->Wsle[Index].u1.Long = 0;
                WorkingSet->WorkingSetSize--;
            }
        }
    }

    ShrinkWsList(WsList);
}

/**
 * @brief Trims process working sets when physical memory runs low.
 * @remarks Runs on the balance set manager thread.
 */
VOID
NTAPI
MmWorkingSetManager(VOID)
{
    PETHREAD CurrentThread = PsGetCurrentThread();
    KIRQL OldIrql;

    /* Cc throttles writes below MmThrottleTop, so free pages before it gets there */
    PFN_NUMBER PlentyPages = max(MmPlentyFreePages, MmThrottleTop + MI_WS_THROTTLE_MARGIN);

    if (MmAvailablePages >= PlentyPages)
        return;

    /* Cache views nobody uses only keep their pages for later reads. Dirty ones are flushed once Cc throttles */
    ULONG CachePagesFreed;
    CcRosTrimCache((ULONG)(PlentyPages - MmAvailablePages), MmAvailablePages < MmThrottleTop, &CachePagesFreed);

    OldIrql = MiAcquireExpansionLock();
    ULONG Count = CountExpansionList();
    MiReleaseExpansionLock(OldIrql);

    while (Count-- && (MmAvailablePages < PlentyPages))
    {
        BOOLEAN TrimHard = MmAvailablePages < MmMinimumFreePages;

        /* Take the working set off the list while we work on it */
        OldIrql = MiAcquireExpansionLock();
        if (IsListEmpty(&MmWorkingSetExpansionHead))
        {
            MiReleaseExpansionLock(OldIrql);
            break;
        }

        PLIST_ENTRY VmListEntry = RemoveHeadList(&MmWorkingSetExpansionHead);
        PMMSUPPORT Vm = CONTAINING_RECORD(VmListEntry, MMSUPPORT, WorkingSetExpansionLinks);
        PEPROCESS Process = NULL;

        /* FIXME: Session & system space unsupported */
        if (MI_IS_PROCESS_WORKING_SET(Vm) && (Vm != MmGetKernelAddressSpace()))
        {
            Process = CONTAINING_RECORD(Vm, EPROCESS, Vm);

            /* The reference keeps it on our side of the list removal in process deletion */
            if (!ObReferenceObjectSafe(Process))
                Process = NULL;
        }

        if (Process == NULL)
        {
            InsertTailList(&MmWorkingSetExpansionHead, VmListEntry);
            MiReleaseExpansionLock(OldIrql);
            continue;
        }

        MiReleaseExpansionLock(OldIrql);

        if (!Process->VmDeleted && ExAcquireRundownProtection(&Process->RundownProtect))
        {
            ASSERT(!KeIsAttachedProcess());
            KeAttachProcess(&Process->Pcb);
            MiLockProcessWorkingSet(Process, CurrentThread);

            if (!Process->VmDeleted)
            {
                ULONG Target = 0;

                if (TrimHard)
                    Target = (ULONG)Vm->WorkingSetSize;
                else if (Vm->WorkingSetSize > Vm->MinimumWorkingSetSize)
                    Target = (ULONG)(Vm->WorkingSetSize - Vm->MinimumWorkingSetSize);

                if (Target != 0)
                {
                    Vm->Flags.BeingTrimmed = 1;
                    TrimWsList(Vm, TrimHard ? MI_WSLE_TRIM_AGE_HARD : MI_WSLE_TRIM_AGE, Target);
                    ShrinkWsList(Vm->VmWorkingSetList);
                    Vm->Flags.BeingTrimmed = 0;
                }
            }

            MiUnlockProcessWorkingSet(Process, CurrentThread);
            KeDetachProcess();
            ExReleaseRundownProtection(&Process->RundownProtect);
        }

        /* Back at the tail, the others get their turn first next time */
        OldIrql = MiAcquireExpansionLock();
        InsertTailList(&MmWorkingSetExpansionHead, VmListEntry);
        MiReleaseExpansionLock(OldIrql);

        ObDereferenceObject(Process);
    }
}

/**
 * @brief Counts the pages of a working set that belong to the process alone.
 *
 * @param[in] Process
 * Process to count, referenced by the caller.
 *
 * @return The private pages in the working set list, zero when the process has no list of its own.
 */
_Use_decl_annotations_
PFN_NUMBER
NTAPI
MmGetPrivateWorkingSetPages(
    PEPROCESS Process)
{
    PETHREAD CurrentThread = PsGetCurrentThread();
    PFN_NUMBER Pages = 0;
    KAPC_STATE ApcState;

    /* Hand built processes share a list that is not set up for this */
    if (Process->Vm.WorkingSetExpansionLinks.Flink == NULL)
        return 0;

    if (!ExAcquireRundownProtection(&Process->RundownProtect))
        return 0;

    KeStackAttachProcess(&Process->Pcb, &ApcState);
    MiLockProcessWorkingSetShared(Process, CurrentThread);

    if (!Process->VmDeleted)
    {
        PMMWSL WsList = Process->Vm.VmWorkingSetList;

        /* Shared pages are the ones entered by address instead of through their PFN */
        for (ULONG Index = 0; Index < WsList->LastEntry; Index++)
        {
            const MMWSLENTRY& Entry = WsList->Wsle[Index].u1.e1;

            if (Entry.Valid && Entry.Direct)
                Pages++;
        }
    }

    MiUnlockProcessWorkingSetShared(Process, CurrentThread);
    KeUnstackDetachProcess(&ApcState);
    ExReleaseRundownProtection(&Process->RundownProtect);
    return Pages;
}

} // extern "C"
