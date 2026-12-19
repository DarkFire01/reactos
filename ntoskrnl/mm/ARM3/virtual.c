/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/mm/ARM3/virtual.c
 * PURPOSE:         ARM Memory Manager Virtual Memory Management
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

#define MI_MAPPED_COPY_PAGES  14
#define MI_POOL_COPY_BYTES    512
#define MI_MAX_TRANSFER_SIZE  64 * 1024

NTSTATUS NTAPI
MiProtectVirtualMemory(IN PEPROCESS Process,
                       IN OUT PVOID *BaseAddress,
                       IN OUT PSIZE_T NumberOfBytesToProtect,
                       IN ULONG NewAccessProtection,
                       OUT PULONG OldAccessProtection  OPTIONAL);

VOID
NTAPI
MiFlushTbAndCapture(IN PMMVAD FoundVad,
                    IN PMMPTE PointerPte,
                    IN ULONG ProtectionMask,
                    IN PMMPFN Pfn1,
                    IN BOOLEAN CaptureDirtyBit);


/* PRIVATE FUNCTIONS **********************************************************/

ULONG
NTAPI
MiCalculatePageCommitment(IN ULONG_PTR StartingAddress,
                          IN ULONG_PTR EndingAddress,
                          IN PMMVAD Vad,
                          IN PEPROCESS Process)
{
    PMMPTE PointerPte, LastPte;
    PMMPDE PointerPde;
    BOOLEAN OnPdeBoundary = TRUE;
#if _MI_PAGING_LEVELS >= 3
    PMMPPE PointerPpe;
    BOOLEAN OnPpeBoundary = TRUE;
#if _MI_PAGING_LEVELS == 4
    PMMPXE PointerPxe;
    BOOLEAN OnPxeBoundary = TRUE;
#endif
#endif

    /* Make sure this all makes sense */
    ASSERT(PsGetCurrentThread()->OwnsProcessWorkingSetExclusive || PsGetCurrentThread()->OwnsProcessWorkingSetShared);
    ASSERT(EndingAddress >= StartingAddress);
    PointerPte = MiAddressToPte(StartingAddress);
    LastPte = MiAddressToPte(EndingAddress);

    /*
     * In case this is a committed VAD, assume the whole range is committed
     * and count the individually decommitted pages.
     * In case it is not, assume the range is not committed and count the individually committed pages.
     */
    ULONG_PTR CommittedPages = Vad->u.VadFlags.MemCommit ? 1 + LastPte - PointerPte : 0;

    while (PointerPte <= LastPte)
    {
#if _MI_PAGING_LEVELS == 4
        /* Check if PXE was ever paged in. */
        if (OnPxeBoundary)
        {
            PointerPxe = MiPteToPxe(PointerPte);

            /* Check that this loop is sane */
            ASSERT(OnPpeBoundary);
            ASSERT(OnPdeBoundary);

            if (PointerPxe->u.Long == 0)
            {
                PointerPxe++;
                PointerPte = MiPxeToPte(PointerPxe);
                continue;
            }

            if (PointerPxe->u.Hard.Valid == 0)
                MiMakeSystemAddressValid(MiPteToPpe(PointerPte), Process);
        }
        ASSERT(PointerPxe->u.Hard.Valid == 1);
#endif

#if _MI_PAGING_LEVELS >= 3
        /* Now PPE */
        if (OnPpeBoundary)
        {
            PointerPpe = MiPteToPpe(PointerPte);

            /* Sanity again */
            ASSERT(OnPdeBoundary);

            if (PointerPpe->u.Long == 0)
            {
                PointerPpe++;
                PointerPte = MiPpeToPte(PointerPpe);
#if _MI_PAGING_LEVELS == 4
                OnPxeBoundary = MiIsPteOnPxeBoundary(PointerPte);
#endif
                continue;
            }

            if (PointerPpe->u.Hard.Valid == 0)
                MiMakeSystemAddressValid(MiPteToPde(PointerPte), Process);
        }
        ASSERT(PointerPpe->u.Hard.Valid == 1);
#endif

        /* Last level is the PDE */
        if (OnPdeBoundary)
        {
            PointerPde = MiPteToPde(PointerPte);
            if (PointerPde->u.Long == 0)
            {
                PointerPde++;
                PointerPte = MiPdeToPte(PointerPde);
#if _MI_PAGING_LEVELS >= 3
                OnPpeBoundary = MiIsPteOnPpeBoundary(PointerPte);
#if _MI_PAGING_LEVELS == 4
                OnPxeBoundary = MiIsPteOnPxeBoundary(PointerPte);
#endif
#endif
                continue;
            }

            if (PointerPde->u.Hard.Valid == 0)
                MiMakeSystemAddressValid(PointerPte, Process);
        }
        ASSERT(PointerPde->u.Hard.Valid == 1);

        /* Is this PTE demand zero? */
        if (PointerPte->u.Long != 0)
        {
            /* It isn't -- is it a decommited, invalid, or faulted PTE? */
            if ((PointerPte->u.Hard.Valid == 0) &&
                (PointerPte->u.Soft.Protection == MM_DECOMMIT) &&
                ((PointerPte->u.Soft.Prototype == 0) ||
                    (PointerPte->u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED)))
            {
                /* It is, so remove it from the count of committed pages if we have to */
                if (Vad->u.VadFlags.MemCommit)
                    CommittedPages--;
            }
            else if (!Vad->u.VadFlags.MemCommit)
            {
                /* It is a valid, non-decommited, non-paged out PTE. Count it in. */
                CommittedPages++;
            }
        }

        /* Move to the next PTE */
        PointerPte++;
        /* Manage page tables */
        OnPdeBoundary = MiIsPteOnPdeBoundary(PointerPte);
#if _MI_PAGING_LEVELS >= 3
        OnPpeBoundary = MiIsPteOnPpeBoundary(PointerPte);
#if _MI_PAGING_LEVELS == 4
        OnPxeBoundary = MiIsPteOnPxeBoundary(PointerPte);
#endif
#endif
    }

    /* Make sure we didn't mess this up */
    ASSERT(CommittedPages <= BYTES_TO_PAGES(EndingAddress - StartingAddress));
    return CommittedPages;
}

ULONG
NTAPI
MiMakeSystemAddressValid(IN PVOID PageTableVirtualAddress,
                         IN PEPROCESS CurrentProcess)
{
    NTSTATUS Status;
    BOOLEAN WsShared = FALSE, WsSafe = FALSE, LockChange = FALSE;
    PETHREAD CurrentThread = PsGetCurrentThread();

    /* Must be a non-pool page table, since those are double-mapped already */
    ASSERT(PageTableVirtualAddress > MM_HIGHEST_USER_ADDRESS);
    ASSERT((PageTableVirtualAddress < MmPagedPoolStart) ||
           (PageTableVirtualAddress > MmPagedPoolEnd));

    /* Working set lock or PFN lock should be held */
    ASSERT(KeAreAllApcsDisabled() == TRUE);

    /* Check if the page table is valid */
    while (!MmIsAddressValid(PageTableVirtualAddress))
    {
        /* Release the working set lock */
        MiUnlockProcessWorkingSetForFault(CurrentProcess,
                                          CurrentThread,
                                          &WsSafe,
                                          &WsShared);

        /* Fault it in */
        Status = MmAccessFault(FALSE, PageTableVirtualAddress, KernelMode, NULL);
        if (!NT_SUCCESS(Status))
        {
            /* This should not fail */
            KeBugCheckEx(KERNEL_DATA_INPAGE_ERROR,
                         1,
                         Status,
                         (ULONG_PTR)CurrentProcess,
                         (ULONG_PTR)PageTableVirtualAddress);
        }

        /* Lock the working set again */
        MiLockProcessWorkingSetForFault(CurrentProcess,
                                        CurrentThread,
                                        WsSafe,
                                        WsShared);

        /* This flag will be useful later when we do better locking */
        LockChange = TRUE;
    }

    /* Let caller know what the lock state is */
    return LockChange;
}

ULONG
NTAPI
MiMakeSystemAddressValidPfn(IN PVOID VirtualAddress,
                            IN KIRQL OldIrql)
{
    NTSTATUS Status;
    BOOLEAN LockChange = FALSE;

    /* Must be e kernel address */
    ASSERT(VirtualAddress > MM_HIGHEST_USER_ADDRESS);

    /* Check if the page is valid */
    while (!MmIsAddressValid(VirtualAddress))
    {
        /* Release the PFN database */
        MiReleasePfnLock(OldIrql);

        /* Fault it in */
        Status = MmAccessFault(FALSE, VirtualAddress, KernelMode, NULL);
        if (!NT_SUCCESS(Status))
        {
            /* This should not fail */
            KeBugCheckEx(KERNEL_DATA_INPAGE_ERROR,
                         3,
                         Status,
                         0,
                         (ULONG_PTR)VirtualAddress);
        }

        /* This flag will be useful later when we do better locking */
        LockChange = TRUE;

        /* Lock the PFN database */
        OldIrql = MiAcquirePfnLock();
    }

    /* Let caller know what the lock state is */
    return LockChange;
}

PFN_COUNT
NTAPI
MiDeleteSystemPageableVm(IN PMMPTE PointerPte,
                         IN PFN_NUMBER PageCount,
                         IN ULONG Flags,
                         OUT PPFN_NUMBER ValidPages)
{
    PFN_COUNT ActualPages = 0;
    PETHREAD CurrentThread = PsGetCurrentThread();
    PMMPFN Pfn1, Pfn2;
    PFN_NUMBER PageFrameIndex, PageTableIndex;
    KIRQL OldIrql;
    PMMSUPPORT WorkingSet;
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);

    /* Session pages are faulted in under the session working set lock */
    WorkingSet = MI_IS_SESSION_PTE(PointerPte) ?
                 &MmSessionSpace->GlobalVirtualAddress->Vm : &MmSystemCacheWs;
    MiLockWorkingSet(CurrentThread, WorkingSet);

    /* Loop all pages */
    while (PageCount)
    {
        /* Make sure there's some data about the page */
        if (PointerPte->u.Long)
        {
            /* Normally this is one possibility -- freeing a valid page */
            if (PointerPte->u.Hard.Valid)
            {
                /* Get the page PFN */
                PageFrameIndex = PFN_FROM_PTE(PointerPte);
                Pfn1 = MiGetPfnEntry(PageFrameIndex);

                /* Should not have any working set data yet */
                ASSERT(Pfn1->u1.WsIndex == 0);

                /* Actual valid, legitimate, pages */
                if (ValidPages) (*ValidPages)++;

                /* Get the page table entry */
                PageTableIndex = Pfn1->u4.PteFrame;
                Pfn2 = MiGetPfnEntry(PageTableIndex);

                /* Destroy the PTE before the page it maps can be handed out again */
                MI_ERASE_PTE(PointerPte);

                /* Lock the PFN database */
                OldIrql = MiAcquirePfnLock();

                /* Delete it the page */
                MI_SET_PFN_DELETED(Pfn1);
                MiDecrementShareCount(Pfn1, PageFrameIndex);

                /* Decrement the page table too */
                MiDecrementShareCount(Pfn2, PageTableIndex);

                /* Release the PFN database */
                MiReleasePfnLock(OldIrql);
            }
            else
            {
                /* As always, only handle current ARM3 scenarios */
                ASSERT(PointerPte->u.Soft.Prototype == 0);
                ASSERT(PointerPte->u.Soft.Transition == 0);

                /*
                 * The only other ARM3 possibility is a demand zero page, which would
                 * mean freeing some of the paged pool pages that haven't even been
                 * touched yet, as part of a larger allocation.
                 *
                 * Right now, we shouldn't expect any page file information in the PTE
                 */
                ASSERT(PointerPte->u.Soft.PageFileHigh == 0);

                /* Destroy the PTE */
                MI_ERASE_PTE(PointerPte);
            }

            /* Actual legitimate pages */
            ActualPages++;
        }

        /* Keep going */
        PointerPte++;
        PageCount--;
    }

    /* Release the working set */
    MiUnlockWorkingSet(CurrentThread, WorkingSet);

    /* Flush the entire TLB */
    KeFlushEntireTb(TRUE, TRUE);

    /* Done */
    return ActualPages;
}

VOID
NTAPI
MiDeletePte(IN PMMPTE PointerPte,
            IN PVOID VirtualAddress,
            IN PEPROCESS CurrentProcess,
            IN PMMPTE PrototypePte)
{
    PMMPFN Pfn1;
    MMPTE TempPte;
    PFN_NUMBER PageFrameIndex;
    PMMPDE PointerPde;

    /* PFN lock must be held */
    MI_ASSERT_PFN_LOCK_HELD();

    /* WorkingSet must be exclusively locked */
    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    /* This must be current process. */
    ASSERT(CurrentProcess == PsGetCurrentProcess());

    /* Capture the PTE */
    TempPte = *PointerPte;

    /* See if the PTE is valid */
    if (TempPte.u.Hard.Valid == 0)
    {
        /* Prototype PTEs are handled by the callers */
        ASSERT(TempPte.u.Soft.Prototype == 0);

        if (!TempPte.u.Soft.Transition)
        {
            /* Paged out, only the paging file copy is left */
            ASSERT(TempPte.u.Soft.PageFileHigh != 0);
            MiReleasePageFileSpace(TempPte);
            MI_ERASE_PTE(PointerPte);
            return;
        }
        else
        {
            /* Get the PFN entry */
            PageFrameIndex = PFN_FROM_PTE(&TempPte);
            Pfn1 = MiGetPfnEntry(PageFrameIndex);

            DPRINT("Pte %p is transitional!\n", PointerPte);

            /* Make sure the saved PTE address is valid */
            ASSERT((PMMPTE)((ULONG_PTR)Pfn1->PteAddress & ~0x1) == PointerPte);

            /* Destroy the PTE */
            MI_ERASE_PTE(PointerPte);

            /* Drop the reference on the page table. */
            MiDecrementShareCount(MiGetPfnEntry(Pfn1->u4.PteFrame), Pfn1->u4.PteFrame);

            /* In case of shared page, the prototype PTE must be in transition, not the process one */
            ASSERT(Pfn1->u3.e1.PrototypePte == 0);

            /* Delete the PFN */
            MI_SET_PFN_DELETED(Pfn1);

            /* It must be either free (refcount == 0) or being written (refcount == 1) */
            ASSERT(Pfn1->u3.e2.ReferenceCount == Pfn1->u3.e1.WriteInProgress);

            /* See if we must free it ourselves, or if it will be freed once I/O is over */
            if (Pfn1->u3.e2.ReferenceCount == 0)
            {
                /* And it should be in standby or modified list */
                ASSERT((Pfn1->u3.e1.PageLocation == ModifiedPageList) || (Pfn1->u3.e1.PageLocation == StandbyPageList));

                /* Unlink it and set its reference count to one */
                MiUnlinkPageFromList(Pfn1);
                Pfn1->u3.e2.ReferenceCount++;

                /* This will put it back in free list and clean properly up */
                MiDecrementReferenceCount(Pfn1, PageFrameIndex);
            }
            return;
        }
    }

    /* Get the PFN entry */
    PageFrameIndex = PFN_FROM_PTE(&TempPte);
    Pfn1 = MiGetPfnEntry(PageFrameIndex);

    /* Check if this is a valid, prototype PTE */
    if (Pfn1->u3.e1.PrototypePte == 1)
    {
        /* Get the PDE and make sure it's faulted in */
        PointerPde = MiPteToPde(PointerPte);
        if (PointerPde->u.Hard.Valid == 0)
        {
#if (_MI_PAGING_LEVELS == 2)
            /* Could be paged pool access from a new process -- synchronize the page directories */
            if (!NT_SUCCESS(MiCheckPdeForPagedPool(VirtualAddress)))
            {
#endif
                /* The PDE must be valid at this point */
                KeBugCheckEx(MEMORY_MANAGEMENT,
                             0x61940,
                             (ULONG_PTR)PointerPte,
                             PointerPte->u.Long,
                             (ULONG_PTR)VirtualAddress);
            }
#if (_MI_PAGING_LEVELS == 2)
        }
#endif
        /* The working set of this process no longer holds it */
        MiRemoveSharedPageFromWorkingSet(VirtualAddress, Pfn1);

        /* Drop the share count on the page table */
        PointerPde = MiPteToPde(PointerPte);
        MiDecrementShareCount(MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber),
            PointerPde->u.Hard.PageFrameNumber);

        /* Writes through this mapping must not be lost when the page is written out */
        if (MI_IS_PAGE_DIRTY(&TempPte))
            Pfn1->u3.e1.Modified = 1;

        /* Drop the share count */
        MiDecrementShareCount(Pfn1, PageFrameIndex);

        /* Either a fork, or this is the shared user data page */
        if ((PointerPte <= MiHighestUserPte) && (PrototypePte != Pfn1->PteAddress))
        {
            /* If it's not the shared user page, then crash, since there's no fork() yet */
            if ((PAGE_ALIGN(VirtualAddress) != (PVOID)USER_SHARED_DATA) ||
                 (MmHighestUserAddress <= (PVOID)USER_SHARED_DATA))
            {
                /* Must be some sort of memory corruption */
                KeBugCheckEx(MEMORY_MANAGEMENT,
                             0x400,
                             (ULONG_PTR)PointerPte,
                             (ULONG_PTR)PrototypePte,
                             (ULONG_PTR)Pfn1->PteAddress);
            }
        }

        /* Erase it */
        MI_ERASE_PTE(PointerPte);
    }
    else
    {
        /* Make sure the saved PTE address is valid */
        if ((PMMPTE)((ULONG_PTR)Pfn1->PteAddress & ~0x1) != PointerPte)
        {
            /* The PFN entry is illegal, or invalid */
            KeBugCheckEx(MEMORY_MANAGEMENT,
                         0x401,
                         (ULONG_PTR)PointerPte,
                         PointerPte->u.Long,
                         (ULONG_PTR)Pfn1->PteAddress);
        }

        /* During teardown MiShrinkWorkingSetList retires all user entries together. */
        if (CurrentProcess->VmDeleted && VirtualAddress <= MM_HIGHEST_USER_ADDRESS)
            Pfn1->u1.WsIndex = 0;
        else if (Pfn1->u1.WsIndex != 0)
            MiRemoveFromWorkingSetList(&CurrentProcess->Vm, VirtualAddress);

        /* Erase the PTE */
        MI_ERASE_PTE(PointerPte);

        /* There should only be 1 shared reference count */
        ASSERT(Pfn1->u2.ShareCount == 1);

        /* Drop the reference on the page table. */
        MiDecrementShareCount(MiGetPfnEntry(Pfn1->u4.PteFrame), Pfn1->u4.PteFrame);

        /* Mark the PFN for deletion and dereference what should be the last ref */
        MI_SET_PFN_DELETED(Pfn1);
        MiDecrementShareCount(Pfn1, PageFrameIndex);

        /* We should eventually do this */
        //CurrentProcess->NumberOfPrivatePages--;
    }

    /* Flush every processor running this process before the page can be reused */
    KeFlushProcessTb();
}

VOID
NTAPI
MiDeleteVirtualAddresses(
    _In_ ULONG_PTR Va,
    _In_ ULONG_PTR EndingAddress,
    _In_opt_ PMMVAD Vad)
{
    PMMPTE PointerPte, PrototypePte;
    PMMPDE PointerPde;
#if (_MI_PAGING_LEVELS >= 3)
    PMMPPE PointerPpe;
#endif
#if (_MI_PAGING_LEVELS >= 4)
    PMMPPE PointerPxe;
#endif
    MMPTE TempPte;
    PEPROCESS CurrentProcess;
    KIRQL OldIrql;
    BOOLEAN SectionVad, RotateVad;

    /* Get the current process */
    CurrentProcess = PsGetCurrentProcess();

    /* Check if this is a section VAD or a VM VAD */
    SectionVad = (BOOLEAN)((Vad) && !(Vad->u.VadFlags.PrivateMemory) && (Vad->FirstPrototypePte));

    /* A rotate view can map frame buffer pages that are not the process' to free */
    RotateVad = (BOOLEAN)((Vad) && (Vad->u.VadFlags.VadType == VadRotatePhysical));

    /* In all cases, we don't support fork() yet */
    ASSERT(CurrentProcess->CloneRoot == NULL);

    /* Loop the PTE for each VA (EndingAddress is inclusive!) */
    while (Va <= EndingAddress)
    {
#if (_MI_PAGING_LEVELS >= 4)
        /* Get the PXE and check if it's valid */
        PointerPxe = MiAddressToPxe((PVOID)Va);
        if (!PointerPxe->u.Hard.Valid)
        {
            /* Check for unmapped range and skip it */
            if (!PointerPxe->u.Long)
            {
                /* Update Va and continue looping */
                Va = (ULONG_PTR)MiPxeToAddress(PointerPxe + 1);
                continue;
            }

            /* Make the PXE valid */
            MiMakeSystemAddressValid(MiPteToAddress(PointerPxe), CurrentProcess);
        }
#endif
#if (_MI_PAGING_LEVELS >= 3)
        /* Get the PPE and check if it's valid */
        PointerPpe = MiAddressToPpe((PVOID)Va);
        if (!PointerPpe->u.Hard.Valid)
        {
            /* Check for unmapped range and skip it */
            if (!PointerPpe->u.Long)
            {
                /* Update Va and continue looping */
                Va = (ULONG_PTR)MiPpeToAddress(PointerPpe + 1);
                continue;
            }

            /* Make the PPE valid */
            MiMakeSystemAddressValid(MiPteToAddress(PointerPpe), CurrentProcess);
        }
#endif
        /* Skip invalid PDEs */
        PointerPde = MiAddressToPde((PVOID)Va);
        if (!PointerPde->u.Long)
        {
            /* Check if all the PDEs are invalid, so there's nothing to free */
            Va = (ULONG_PTR)MiPdeToAddress(PointerPde + 1);
            continue;
        }

        /* Now check if the PDE is mapped in */
        if (!PointerPde->u.Hard.Valid)
        {
            /* It isn't, so map it in */
            PointerPte = MiPteToAddress(PointerPde);
            MiMakeSystemAddressValid(PointerPte, CurrentProcess);
        }

        /* Now we should have a valid PDE, mapped in, and still have some VA */
        ASSERT(PointerPde->u.Hard.Valid == 1);
        ASSERT(Va <= EndingAddress);

        /* Lock the PFN Database while we delete the PTEs */
        OldIrql = MiAcquirePfnLock();
        PointerPte = MiAddressToPte(Va);
        do
        {
            /* Making sure the PDE is still valid */
            ASSERT(PointerPde->u.Hard.Valid == 1);

            /* Capture the PDE and make sure it exists */
            TempPte = *PointerPte;
            if (TempPte.u.Long)
            {
                /* Check if the PTE is actually mapped in */
                if (MI_IS_MAPPED_PTE(&TempPte))
                {
                    /* Check for prototype PTE */
                    if ((TempPte.u.Hard.Valid == 0) &&
                        (TempPte.u.Soft.Prototype == 1))
                    {
                        /* Just nuke it */
                        MI_ERASE_PTE(PointerPte);
                    }
                    else if (RotateVad &&
                             (TempPte.u.Hard.Valid == 1) &&
                             MiIsPteMappingForeignPage(PointerPte, &TempPte))
                    {
                        /* Only the mapping goes, the page stays with its owner */
                        MI_ERASE_PTE(PointerPte);
                        MiDecrementShareCount(MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber),
                                              PointerPde->u.Hard.PageFrameNumber);
                        KeFlushProcessTb();
                    }
                    else
                    {
                        /* A valid page of a section view must come from the view's prototype PTE */
                        PrototypePte = NULL;
                        if (SectionVad && (TempPte.u.Hard.Valid == 1))
                            PrototypePte = MI_GET_PROTOTYPE_PTE_FOR_VPN(Vad, Va >> PAGE_SHIFT);

                        /* Delete the PTE proper */
                        MiDeletePte(PointerPte,
                                    (PVOID)Va,
                                    CurrentProcess,
                                    PrototypePte);
                    }
                }
                else
                {
                    /* The PTE was never mapped, just nuke it here */
                    MI_ERASE_PTE(PointerPte);
                }

                if (MiDecrementPageTableReferences((PVOID)Va) == 0)
                {
                    ASSERT(PointerPde->u.Long != 0);

                    /* Delete the PDE proper */
                    MiDeletePde(PointerPde, CurrentProcess);

                    /* Continue with the next PDE */
                    Va = (ULONG_PTR)MiPdeToAddress(PointerPde + 1);
                    break;
                }
            }

            /* Update the address and PTE for it */
            Va += PAGE_SIZE;
            PointerPte++;
        } while ((Va & (PDE_MAPPED_VA - 1)) && (Va <= EndingAddress));

#ifdef _M_ARM64
        /*
         * The pages and page tables freed above go back to the lists once the PFN lock drops.
         * ASID tagged translations outlive a context switch, so no processor may keep one.
         */
        KeFlushProcessTb();
#endif

        /* Release the lock */
        MiReleasePfnLock(OldIrql);

        if (Va > EndingAddress) return;
    }
}

/**
 * @brief Removes the PTEs of a view that maps pages without referencing them.
 *
 * @param[in] StartingAddress
 * First page of the view.
 *
 * @param[in] EndingAddress
 * Last address of the view.
 *
 * @remarks The working set lock of the current process must be held exclusively.
 */
VOID
NTAPI
MiDeletePhysicalViewAddresses(
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress)
{
    PEPROCESS Process = PsGetCurrentProcess();
    ULONG_PTR Address = StartingAddress;
    PFN_NUMBER PageTable;
    PMMPDE PointerPde;
    PMMPTE PointerPte;
    KIRQL OldIrql;

    ASSERT(MM_ANY_WS_LOCK_HELD_EXCLUSIVE(PsGetCurrentThread()));

    OldIrql = MiAcquirePfnLock();

    while ((Address >= StartingAddress) && (Address <= EndingAddress))
    {
#if (_MI_PAGING_LEVELS >= 4)
        if (MiAddressToPxe((PVOID)Address)->u.Long == 0)
        {
            Address = (ULONG_PTR)MiPxeToAddress(MiAddressToPxe((PVOID)Address) + 1);
            continue;
        }
#endif
#if (_MI_PAGING_LEVELS >= 3)
        if (MiAddressToPpe((PVOID)Address)->u.Long == 0)
        {
            Address = (ULONG_PTR)MiPpeToAddress(MiAddressToPpe((PVOID)Address) + 1);
            continue;
        }
#endif
        PointerPde = MiAddressToPde((PVOID)Address);
        if (PointerPde->u.Long == 0)
        {
            Address = (ULONG_PTR)MiPdeToAddress(PointerPde + 1);
            continue;
        }

        /* Page tables of user space are never trimmed */
        ASSERT(PointerPde->u.Hard.Valid == 1);

        PointerPte = MiAddressToPte((PVOID)Address);
        if (PointerPte->u.Long != 0)
        {
            ASSERT(PointerPte->u.Hard.Valid == 1);
            MI_ERASE_PTE(PointerPte);

            PageTable = PointerPde->u.Hard.PageFrameNumber;
            MiDecrementShareCount(MiGetPfnEntry(PageTable), PageTable);

            if (MiDecrementPageTableReferences((PVOID)Address) == 0)
            {
                MiDeletePde(PointerPde, Process);
                Address = (ULONG_PTR)MiPdeToAddress(PointerPde + 1);
                continue;
            }
        }

        Address += PAGE_SIZE;
    }

    KeFlushProcessTb();
    MiReleasePfnLock(OldIrql);
}

LONG
MiGetExceptionInfo(IN PEXCEPTION_POINTERS ExceptionInfo,
                   OUT PBOOLEAN HaveBadAddress,
                   OUT PULONG_PTR BadAddress)
{
    PEXCEPTION_RECORD ExceptionRecord;
    PAGED_CODE();

    //
    // Assume default
    //
    *HaveBadAddress = FALSE;

    //
    // Get the exception record
    //
    ExceptionRecord = ExceptionInfo->ExceptionRecord;

    //
    // Look at the exception code
    //
    if ((ExceptionRecord->ExceptionCode == STATUS_ACCESS_VIOLATION) ||
        (ExceptionRecord->ExceptionCode == STATUS_GUARD_PAGE_VIOLATION) ||
        (ExceptionRecord->ExceptionCode == STATUS_IN_PAGE_ERROR))
    {
        //
        // We can tell the address if we have more than one parameter
        //
        if (ExceptionRecord->NumberParameters > 1)
        {
            //
            // Return the address
            //
            *HaveBadAddress = TRUE;
            *BadAddress = ExceptionRecord->ExceptionInformation[1];
        }
    }

    //
    // Continue executing the next handler
    //
    return EXCEPTION_EXECUTE_HANDLER;
}

NTSTATUS
NTAPI
MiDoMappedCopy(IN PEPROCESS SourceProcess,
               IN PVOID SourceAddress,
               IN PEPROCESS TargetProcess,
               OUT PVOID TargetAddress,
               IN SIZE_T BufferSize,
               IN KPROCESSOR_MODE PreviousMode,
               OUT PSIZE_T ReturnSize)
{
    PFN_NUMBER MdlBuffer[(sizeof(MDL) / sizeof(PFN_NUMBER)) + MI_MAPPED_COPY_PAGES + 1];
    PMDL Mdl = (PMDL)MdlBuffer;
    SIZE_T TotalSize, CurrentSize, RemainingSize;
    volatile BOOLEAN FailedInProbe = FALSE;
    volatile BOOLEAN PagesLocked = FALSE;
    PVOID CurrentAddress = SourceAddress, CurrentTargetAddress = TargetAddress;
    volatile PVOID MdlAddress = NULL;
    KAPC_STATE ApcState;
    BOOLEAN HaveBadAddress;
    ULONG_PTR BadAddress;
    NTSTATUS Status = STATUS_SUCCESS;
    PAGED_CODE();

    //
    // Calculate the maximum amount of data to move
    //
    TotalSize = MI_MAPPED_COPY_PAGES * PAGE_SIZE;
    if (BufferSize <= TotalSize) TotalSize = BufferSize;
    CurrentSize = TotalSize;
    RemainingSize = BufferSize;

    //
    // Loop as long as there is still data
    //
    while (RemainingSize > 0)
    {
        //
        // Check if this transfer will finish everything off
        //
        if (RemainingSize < CurrentSize) CurrentSize = RemainingSize;

        //
        // Attach to the source address space
        //
        KeStackAttachProcess(&SourceProcess->Pcb, &ApcState);

        //
        // Check state for this pass
        //
        ASSERT(MdlAddress == NULL);
        ASSERT(PagesLocked == FALSE);
        ASSERT(FailedInProbe == FALSE);

        //
        // Protect user-mode copy
        //
        _SEH2_TRY
        {
            //
            // If this is our first time, probe the buffer
            //
            if ((CurrentAddress == SourceAddress) && (PreviousMode != KernelMode))
            {
                //
                // Catch a failure here
                //
                FailedInProbe = TRUE;

                //
                // Do the probe
                //
                ProbeForRead(SourceAddress, BufferSize, sizeof(CHAR));

                //
                // Passed
                //
                FailedInProbe = FALSE;
            }

            //
            // Initialize and probe and lock the MDL
            //
            MmInitializeMdl(Mdl, CurrentAddress, CurrentSize);
            MmProbeAndLockPages(Mdl, PreviousMode, IoReadAccess);
            PagesLocked = TRUE;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END

        /* Detach from source process */
        KeUnstackDetachProcess(&ApcState);

        if (Status != STATUS_SUCCESS)
        {
            goto Exit;
        }

        //
        // Now map the pages
        //
        MdlAddress = MmMapLockedPagesSpecifyCache(Mdl,
                                                  KernelMode,
                                                  MmCached,
                                                  NULL,
                                                  FALSE,
                                                  HighPagePriority);
        if (!MdlAddress)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        //
        // Grab to the target process
        //
        KeStackAttachProcess(&TargetProcess->Pcb, &ApcState);

        _SEH2_TRY
        {
            //
            // Check if this is our first time through
            //
            if ((CurrentTargetAddress == TargetAddress) && (PreviousMode != KernelMode))
            {
                //
                // Catch a failure here
                //
                FailedInProbe = TRUE;

                //
                // Do the probe
                //
                ProbeForWrite(TargetAddress, BufferSize, sizeof(CHAR));

                //
                // Passed
                //
                FailedInProbe = FALSE;
            }

            //
            // Now do the actual move
            //
            RtlCopyMemory(CurrentTargetAddress, MdlAddress, CurrentSize);
        }
        _SEH2_EXCEPT(MiGetExceptionInfo(_SEH2_GetExceptionInformation(),
                                        &HaveBadAddress,
                                        &BadAddress))
        {
            *ReturnSize = BufferSize - RemainingSize;
            //
            // Check if we failed during the probe
            //
            if (FailedInProbe)
            {
                //
                // Exit
                //
                Status = _SEH2_GetExceptionCode();
            }
            else
            {
                //
                // Othewise we failed during the move.
                // Check if we know exactly where we stopped copying
                //
                if (HaveBadAddress)
                {
                    //
                    // Return the exact number of bytes copied
                    //
                    *ReturnSize = BadAddress - (ULONG_PTR)SourceAddress;
                }
                //
                // Return partial copy
                //
                Status = STATUS_PARTIAL_COPY;
            }
        }
        _SEH2_END;

        /* Detach from target process */
        KeUnstackDetachProcess(&ApcState);

        //
        // Check for SEH status
        //
        if (Status != STATUS_SUCCESS)
        {
            goto Exit;
        }

        //
        // Unmap and unlock
        //
        MmUnmapLockedPages(MdlAddress, Mdl);
        MdlAddress = NULL;
        MmUnlockPages(Mdl);
        PagesLocked = FALSE;

        //
        // Update location and size
        //
        RemainingSize -= CurrentSize;
        CurrentAddress = (PVOID)((ULONG_PTR)CurrentAddress + CurrentSize);
        CurrentTargetAddress = (PVOID)((ULONG_PTR)CurrentTargetAddress + CurrentSize);
    }

Exit:
    if (MdlAddress != NULL)
        MmUnmapLockedPages(MdlAddress, Mdl);
    if (PagesLocked)
        MmUnlockPages(Mdl);

    //
    // All bytes read
    //
    if (Status == STATUS_SUCCESS)
        *ReturnSize = BufferSize;
    return Status;
}

NTSTATUS
NTAPI
MiDoPoolCopy(IN PEPROCESS SourceProcess,
             IN PVOID SourceAddress,
             IN PEPROCESS TargetProcess,
             OUT PVOID TargetAddress,
             IN SIZE_T BufferSize,
             IN KPROCESSOR_MODE PreviousMode,
             OUT PSIZE_T ReturnSize)
{
    UCHAR StackBuffer[MI_POOL_COPY_BYTES];
    SIZE_T TotalSize, CurrentSize, RemainingSize;
    volatile BOOLEAN FailedInProbe = FALSE, HavePoolAddress = FALSE;
    PVOID CurrentAddress = SourceAddress, CurrentTargetAddress = TargetAddress;
    PVOID PoolAddress;
    KAPC_STATE ApcState;
    BOOLEAN HaveBadAddress;
    ULONG_PTR BadAddress;
    NTSTATUS Status = STATUS_SUCCESS;
    PAGED_CODE();

    DPRINT("Copying %Iu bytes from process %p (address %p) to process %p (Address %p)\n",
        BufferSize, SourceProcess, SourceAddress, TargetProcess, TargetAddress);

    //
    // Calculate the maximum amount of data to move
    //
    TotalSize = MI_MAX_TRANSFER_SIZE;
    if (BufferSize <= MI_MAX_TRANSFER_SIZE) TotalSize = BufferSize;
    CurrentSize = TotalSize;
    RemainingSize = BufferSize;

    //
    // Check if we can use the stack
    //
    if (BufferSize <= MI_POOL_COPY_BYTES)
    {
        //
        // Use it
        //
        PoolAddress = (PVOID)StackBuffer;
    }
    else
    {
        //
        // Allocate pool
        //
        PoolAddress = ExAllocatePoolWithTag(NonPagedPool, TotalSize, 'VmRw');
        if (!PoolAddress) ASSERT(FALSE);
        HavePoolAddress = TRUE;
    }

    //
    // Loop as long as there is still data
    //
    while (RemainingSize > 0)
    {
        //
        // Check if this transfer will finish everything off
        //
        if (RemainingSize < CurrentSize) CurrentSize = RemainingSize;

        //
        // Attach to the source address space
        //
        KeStackAttachProcess(&SourceProcess->Pcb, &ApcState);

        /* Check that state is sane */
        ASSERT(FailedInProbe == FALSE);
        ASSERT(Status == STATUS_SUCCESS);

        //
        // Protect user-mode copy
        //
        _SEH2_TRY
        {
            //
            // If this is our first time, probe the buffer
            //
            if ((CurrentAddress == SourceAddress) && (PreviousMode != KernelMode))
            {
                //
                // Catch a failure here
                //
                FailedInProbe = TRUE;

                //
                // Do the probe
                //
                ProbeForRead(SourceAddress, BufferSize, sizeof(CHAR));

                //
                // Passed
                //
                FailedInProbe = FALSE;
            }

            //
            // Do the copy
            //
            RtlCopyMemory(PoolAddress, CurrentAddress, CurrentSize);
        }
        _SEH2_EXCEPT(MiGetExceptionInfo(_SEH2_GetExceptionInformation(),
                                        &HaveBadAddress,
                                        &BadAddress))
        {
            *ReturnSize = BufferSize - RemainingSize;

            //
            // Check if we failed during the probe
            //
            if (FailedInProbe)
            {
                //
                // Exit
                //
                Status = _SEH2_GetExceptionCode();
            }
            else
            {
                //
                // We failed during the move.
                // Check if we know exactly where we stopped copying
                //
                if (HaveBadAddress)
                {
                    //
                    // Return the exact number of bytes copied
                    //
                    *ReturnSize = BadAddress - (ULONG_PTR)SourceAddress;
                }
                //
                // Return partial copy
                //
                Status = STATUS_PARTIAL_COPY;
            }
        }
        _SEH2_END

        /* Let go of the source */
        KeUnstackDetachProcess(&ApcState);

        if (Status != STATUS_SUCCESS)
        {
            goto Exit;
        }

        /* Grab the target process */
        KeStackAttachProcess(&TargetProcess->Pcb, &ApcState);

        _SEH2_TRY
        {
            //
            // Check if this is our first time through
            //
            if ((CurrentTargetAddress == TargetAddress) && (PreviousMode != KernelMode))
            {
                //
                // Catch a failure here
                //
                FailedInProbe = TRUE;

                //
                // Do the probe
                //
                ProbeForWrite(TargetAddress, BufferSize, sizeof(CHAR));

                //
                // Passed
                //
                FailedInProbe = FALSE;
            }

            //
            // Now do the actual move
            //
            RtlCopyMemory(CurrentTargetAddress, PoolAddress, CurrentSize);
        }
        _SEH2_EXCEPT(MiGetExceptionInfo(_SEH2_GetExceptionInformation(),
                                        &HaveBadAddress,
                                        &BadAddress))
        {
            *ReturnSize = BufferSize - RemainingSize;
            //
            // Check if we failed during the probe
            //
            if (FailedInProbe)
            {
                //
                // Exit
                //
                Status = _SEH2_GetExceptionCode();
            }
            else
            {
                //
                // Otherwise we failed during the move.
                // Check if we know exactly where we stopped copying
                //
                if (HaveBadAddress)
                {
                    //
                    // Return the exact number of bytes copied
                    //
                    *ReturnSize = BadAddress - (ULONG_PTR)SourceAddress;
                }
                //
                // Return partial copy
                //
                Status = STATUS_PARTIAL_COPY;
            }
        }
        _SEH2_END;

        //
        // Detach from target
        //
        KeUnstackDetachProcess(&ApcState);

        //
        // Check for SEH status
        //
        if (Status != STATUS_SUCCESS)
        {
            goto Exit;
        }

        //
        // Update location and size
        //
        RemainingSize -= CurrentSize;
        CurrentAddress = (PVOID)((ULONG_PTR)CurrentAddress + CurrentSize);
        CurrentTargetAddress = (PVOID)((ULONG_PTR)CurrentTargetAddress +
                                       CurrentSize);
    }

Exit:
    //
    // Check if we had allocated pool
    //
    if (HavePoolAddress)
        ExFreePoolWithTag(PoolAddress, 'VmRw');

    //
    // All bytes read
    //
    if (Status == STATUS_SUCCESS)
        *ReturnSize = BufferSize;
    return Status;
}

NTSTATUS
NTAPI
MmCopyVirtualMemory(IN PEPROCESS SourceProcess,
                    IN PVOID SourceAddress,
                    IN PEPROCESS TargetProcess,
                    OUT PVOID TargetAddress,
                    IN SIZE_T BufferSize,
                    IN KPROCESSOR_MODE PreviousMode,
                    OUT PSIZE_T ReturnSize)
{
    NTSTATUS Status;
    PEPROCESS Process = SourceProcess;

    //
    // Don't accept zero-sized buffers
    //
    if (!BufferSize) return STATUS_SUCCESS;

    //
    // If we are copying from ourselves, lock the target instead
    //
    if (SourceProcess == PsGetCurrentProcess()) Process = TargetProcess;

    //
    // Acquire rundown protection
    //
    if (!ExAcquireRundownProtection(&Process->RundownProtect))
    {
        //
        // Fail
        //
        return STATUS_PROCESS_IS_TERMINATING;
    }

    //
    // See if we should use the pool copy
    //
    if (BufferSize > MI_POOL_COPY_BYTES)
    {
        //
        // Use MDL-copy
        //
        Status = MiDoMappedCopy(SourceProcess,
                                SourceAddress,
                                TargetProcess,
                                TargetAddress,
                                BufferSize,
                                PreviousMode,
                                ReturnSize);
    }
    else
    {
        //
        // Do pool copy
        //
        Status = MiDoPoolCopy(SourceProcess,
                              SourceAddress,
                              TargetProcess,
                              TargetAddress,
                              BufferSize,
                              PreviousMode,
                              ReturnSize);
    }

    //
    // Release the lock
    //
    ExReleaseRundownProtection(&Process->RundownProtect);
    return Status;
}

NTSTATUS
NTAPI
MmFlushVirtualMemory(IN PEPROCESS Process,
                     IN OUT PVOID *BaseAddress,
                     IN OUT PSIZE_T RegionSize,
                     OUT PIO_STATUS_BLOCK IoStatusBlock)
{
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR StartingAddress, EndingAddress, Va;
    PCONTROL_AREA ControlArea = NULL;
    ULONG64 StartPage = 0, EndPage = 0;
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    PMMPTE PointerPte;
    NTSTATUS Status;
    MMPTE TempPte;
    KIRQL OldIrql;
    PMMVAD Vad;
    PMMPFN Pfn1;
    PAGED_CODE();

    IoStatusBlock->Status = STATUS_SUCCESS;
    IoStatusBlock->Information = 0;

    StartingAddress = (ULONG_PTR)PAGE_ALIGN(*BaseAddress);

    if (PsGetCurrentProcess() != Process)
    {
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    MmLockAddressSpace(&Process->Vm);

    Vad = MiLocateAddress((PVOID)StartingAddress);
    if (!(Vad) || (Vad->u.VadFlags.PrivateMemory))
    {
        Status = STATUS_NOT_MAPPED_VIEW;
        goto Quit;
    }

    if (*RegionSize == 0)
        EndingAddress = (Vad->EndingVpn << PAGE_SHIFT) | (PAGE_SIZE - 1);
    else
        EndingAddress = ((ULONG_PTR)*BaseAddress + *RegionSize - 1) | (PAGE_SIZE - 1);

    if ((EndingAddress < StartingAddress) || ((EndingAddress >> PAGE_SHIFT) > Vad->EndingVpn))
    {
        Status = STATUS_NOT_MAPPED_VIEW;
        goto Quit;
    }

    ControlArea = Vad->ControlArea;
    if (!(ControlArea) || !(ControlArea->FilePointer))
    {
        /* Only the paging file backs this view */
        ControlArea = NULL;
        Status = STATUS_NOT_MAPPED_DATA;
        goto Quit;
    }

    /* Image pages are never written back to the file */
    if (ControlArea->u.Flags.Image)
    {
        ControlArea = NULL;
        Status = STATUS_SUCCESS;
        goto Quit;
    }

    /* Writes through this view are only known to its page tables so far */
    MiLockProcessWorkingSetUnsafe(Process, Thread);
    for (Va = StartingAddress; Va < EndingAddress; Va += PAGE_SIZE)
    {
        PointerPte = MiAddressToPte((PVOID)Va);
        if (!MmIsAddressValid(PointerPte))
            continue;

        TempPte = *PointerPte;
        if (!(TempPte.u.Hard.Valid) || !MI_IS_PAGE_DIRTY(&TempPte))
            continue;

        OldIrql = MiAcquirePfnLock();
        Pfn1 = MI_PFN_ELEMENT(PFN_FROM_PTE(&TempPte));
        if (Pfn1->u3.e1.PrototypePte)
        {
            Pfn1->u3.e1.Modified = 1;
            MI_MAKE_CLEAN_PAGE(&TempPte);
            MI_UPDATE_VALID_PTE(PointerPte, TempPte);
            KeInvalidateTlbEntry((PVOID)Va);
        }
        MiReleasePfnLock(OldIrql);
    }
    MiUnlockProcessWorkingSetUnsafe(Process, Thread);

    StartPage = (((ULONG64)Vad->u2.VadFlags2.FileOffset << 16) >> PAGE_SHIFT) +
                ((StartingAddress >> PAGE_SHIFT) - Vad->StartingVpn);
    EndPage = StartPage + ((EndingAddress - StartingAddress + 1) >> PAGE_SHIFT);

    OldIrql = MiAcquirePfnLock();
    MiReferenceDataFileMapForIoUnsafe(ControlArea);
    MiReleasePfnLock(OldIrql);

    Status = STATUS_SUCCESS;

Quit:
    MmUnlockAddressSpace(&Process->Vm);
    if (Attached)
        KeUnstackDetachProcess(&ApcState);

    if (ControlArea)
    {
        Status = MiFlushDataFileView(ControlArea, StartPage, EndPage, IoStatusBlock);
        MiDereferenceDataFileMapForIo(ControlArea);

        *BaseAddress = (PVOID)StartingAddress;
        *RegionSize = EndingAddress - StartingAddress + 1;
    }

    return Status;
}

ULONG
NTAPI
MiGetPageProtection(IN PMMPTE PointerPte)
{
    MMPTE TempPte;
    PMMPFN Pfn;
    PEPROCESS CurrentProcess;
    PETHREAD CurrentThread;
    BOOLEAN WsSafe, WsShared;
    ULONG Protect;
    KIRQL OldIrql;
    PAGED_CODE();

    /* Copy this PTE's contents */
    TempPte = *PointerPte;

    /* Assure it's not totally zero */
    ASSERT(TempPte.u.Long);

    /* Check for a special prototype format */
    if ((TempPte.u.Soft.Valid == 0) &&
        (TempPte.u.Soft.Prototype == 1))
    {
        /* Check if the prototype PTE is not yet pointing to a PTE */
        if (TempPte.u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED)
        {
            /* The prototype PTE contains the protection */
            return MmProtectToValue[TempPte.u.Soft.Protection];
        }

        /* Get a pointer to the underlying shared PTE */
        PointerPte = MiProtoPteToPte(&TempPte);

        /* Since the PTE we want to read can be paged out at any time, we need
           to release the working set lock first, so that it can be paged in */
        CurrentThread = PsGetCurrentThread();
        CurrentProcess = PsGetCurrentProcess();
        MiUnlockProcessWorkingSetForFault(CurrentProcess,
                                          CurrentThread,
                                          &WsSafe,
                                          &WsShared);

        /* Now read the PTE value */
        TempPte = *PointerPte;

        /* Check if that one is invalid */
        if (!TempPte.u.Hard.Valid)
        {
            /* We get the protection directly from this PTE */
            Protect = MmProtectToValue[TempPte.u.Soft.Protection];
        }
        else
        {
            /* The PTE is valid, so we might need to get the protection from
               the PFN. Lock the PFN database */
            OldIrql = MiAcquirePfnLock();

            /* Check if the PDE is still valid */
            if (MiAddressToPte(PointerPte)->u.Hard.Valid == 0)
            {
                /* It's not, make it valid */
                MiMakeSystemAddressValidPfn(PointerPte, OldIrql);
            }

            /* Now it's safe to read the PTE value again */
            TempPte = *PointerPte;
            ASSERT(TempPte.u.Long != 0);

            /* Check again if the PTE is invalid */
            if (!TempPte.u.Hard.Valid)
            {
                /* The PTE is not valid, so we can use it's protection field */
                Protect = MmProtectToValue[TempPte.u.Soft.Protection];
            }
            else
            {
                /* The PTE is valid, so we can find the protection in the
                   OriginalPte field of the PFN */
                Pfn = MI_PFN_ELEMENT(TempPte.u.Hard.PageFrameNumber);
                Protect = MmProtectToValue[Pfn->OriginalPte.u.Soft.Protection];
            }

            /* Release the PFN database */
            MiReleasePfnLock(OldIrql);
        }

        /* Lock the working set again */
        MiLockProcessWorkingSetForFault(CurrentProcess,
                                        CurrentThread,
                                        WsSafe,
                                        WsShared);

        return Protect;
    }

    /* In the easy case of transition or demand zero PTE just return its protection */
    if (!TempPte.u.Hard.Valid) return MmProtectToValue[TempPte.u.Soft.Protection];

    /* If we get here, the PTE is valid, so look up the page in PFN database */
    Pfn = MiGetPfnEntry(TempPte.u.Hard.PageFrameNumber);
    if (!Pfn->u3.e1.PrototypePte)
    {
        /* Return protection of the original pte */
        ASSERT(Pfn->u4.AweAllocation == 0);
        return MmProtectToValue[Pfn->OriginalPte.u.Soft.Protection];
    }

    /* Shared pages keep no protection per mapping, rebuild it from the PTE */
#ifdef _M_AMD64
    Protect = MI_IS_PAGE_EXECUTABLE(&TempPte) ? MM_EXECUTE : 0;
#else
    Protect = Pfn->OriginalPte.u.Soft.Protection & MM_EXECUTE;
#endif
    if (MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
        Protect |= MM_WRITECOPY;
    else if (MI_IS_PAGE_WRITEABLE(&TempPte))
        Protect |= MM_READWRITE;
    else
        Protect |= MM_READONLY;

    return MmProtectToValue[Protect];
}

ULONG
NTAPI
MiQueryAddressState(IN PVOID Va,
                    IN PMMVAD Vad,
                    IN PEPROCESS TargetProcess,
                    OUT PULONG ReturnedProtect,
                    OUT PVOID *NextVa)
{

    PMMPTE PointerPte, ProtoPte;
    PMMPDE PointerPde;
#if (_MI_PAGING_LEVELS >= 3)
    PMMPPE PointerPpe;
#endif
#if (_MI_PAGING_LEVELS >= 4)
    PMMPXE PointerPxe;
#endif
    MMPTE TempPte, TempProtoPte;
    BOOLEAN DemandZeroPte = TRUE, ValidPte = FALSE;
    ULONG State = MEM_RESERVE, Protect = 0;
    ASSERT((Vad->StartingVpn <= ((ULONG_PTR)Va >> PAGE_SHIFT)) &&
           (Vad->EndingVpn >= ((ULONG_PTR)Va >> PAGE_SHIFT)));

    /* Physical memory views are mapped whole when they are created */
    if (Vad->u.VadFlags.VadType == VadDevicePhysicalMemory)
    {
        *NextVa = (PVOID)((ULONG_PTR)Va + PAGE_SIZE);
        *ReturnedProtect = MmProtectToValue[Vad->u.VadFlags.Protection];
        return MEM_COMMIT;
    }

    /* Only normal, image and rotate VADs supported */
    ASSERT((Vad->u.VadFlags.VadType == VadNone) ||
           (Vad->u.VadFlags.VadType == VadImageMap) ||
           (Vad->u.VadFlags.VadType == VadRotatePhysical));

    /* Get the PDE and PTE for the address */
    PointerPde = MiAddressToPde(Va);
    PointerPte = MiAddressToPte(Va);
#if (_MI_PAGING_LEVELS >= 3)
    PointerPpe = MiAddressToPpe(Va);
#endif
#if (_MI_PAGING_LEVELS >= 4)
    PointerPxe = MiAddressToPxe(Va);
#endif

    /* Return the next range */
    *NextVa = (PVOID)((ULONG_PTR)Va + PAGE_SIZE);

    do
    {
#if (_MI_PAGING_LEVELS >= 4)
        /* Does the PXE exist? */
        if (PointerPxe->u.Long == 0)
        {
            /* It does not, next range starts at the next PXE */
            *NextVa = MiPxeToAddress(PointerPxe + 1);
            break;
        }

        /* Is the PXE valid? */
        if (PointerPxe->u.Hard.Valid == 0)
        {
            /* Is isn't, fault it in (make the PPE accessible) */
            MiMakeSystemAddressValid(PointerPpe, TargetProcess);
        }
#endif
#if (_MI_PAGING_LEVELS >= 3)
        /* Does the PPE exist? */
        if (PointerPpe->u.Long == 0)
        {
            /* It does not, next range starts at the next PPE */
            *NextVa = MiPpeToAddress(PointerPpe + 1);
            break;
        }

        /* Is the PPE valid? */
        if (PointerPpe->u.Hard.Valid == 0)
        {
            /* Is isn't, fault it in (make the PDE accessible) */
            MiMakeSystemAddressValid(PointerPde, TargetProcess);
        }
#endif

        /* Does the PDE exist? */
        if (PointerPde->u.Long == 0)
        {
            /* It does not, next range starts at the next PDE */
            *NextVa = MiPdeToAddress(PointerPde + 1);
            break;
        }

        /* Is the PDE valid? */
        if (PointerPde->u.Hard.Valid == 0)
        {
            /* Is isn't, fault it in (make the PTE accessible) */
            MiMakeSystemAddressValid(PointerPte, TargetProcess);
        }

        /* We have a PTE that we can access now! */
        ValidPte = TRUE;

    } while (FALSE);

    /* Is it safe to try reading the PTE? */
    if (ValidPte)
    {
        /* FIXME: watch out for large pages */
        ASSERT(!MI_IS_PAGE_LARGE(PointerPde));

        /* Capture the PTE */
        TempPte = *PointerPte;
        if (TempPte.u.Long != 0)
        {
            /* The PTE is valid, so it's not zeroed out */
            DemandZeroPte = FALSE;

            /* Is it a decommited, invalid, or faulted PTE? */
            if ((TempPte.u.Soft.Protection == MM_DECOMMIT) &&
                (TempPte.u.Hard.Valid == 0) &&
                ((TempPte.u.Soft.Prototype == 0) ||
                 (TempPte.u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED)))
            {
                /* Otherwise our defaults should hold */
                ASSERT(Protect == 0);
                ASSERT(State == MEM_RESERVE);
            }
            else
            {
                /* This means it's committed */
                State = MEM_COMMIT;

                /* We don't support these */
                ASSERT(Vad->u.VadFlags.VadType != VadDevicePhysicalMemory);
                ASSERT(Vad->u.VadFlags.VadType != VadAwe);

                /* A rotated frame buffer page has no PFN of ours, the view says what it is */
                if ((Vad->u.VadFlags.VadType == VadRotatePhysical) &&
                    (TempPte.u.Hard.Valid == 1) &&
                    MiIsPteMappingForeignPage(PointerPte, &TempPte))
                {
                    Protect = MmProtectToValue[Vad->u.VadFlags.Protection];
                }
                else
                {
                    /* Get protection state of this page */
                    Protect = MiGetPageProtection(PointerPte);
                }
            }
        }
    }

    /* Check if this was a demand-zero PTE, since we need to find the state */
    if (DemandZeroPte)
    {
        /* Not yet handled */
        ASSERT(Vad->u.VadFlags.VadType != VadDevicePhysicalMemory);
        ASSERT(Vad->u.VadFlags.VadType != VadAwe);

        /* Check if this is private commited memory, or an section-backed VAD */
        if ((Vad->u.VadFlags.PrivateMemory == 0) && (Vad->ControlArea))
        {
            /* Tell caller about the next range */
            *NextVa = (PVOID)((ULONG_PTR)Va + PAGE_SIZE);

            /* Get the prototype PTE for this VAD */
            ProtoPte = MI_GET_PROTOTYPE_PTE_FOR_VPN(Vad,
                                                    (ULONG_PTR)Va >> PAGE_SHIFT);
            if (ProtoPte)
            {
                /* We should unlock the working set, but it's not being held! */

                /* Is the prototype PTE actually valid (committed)? */
                TempProtoPte = *ProtoPte;
                if (TempProtoPte.u.Long)
                {
                    /* Image pages carry the protection of their section */
                    State = MEM_COMMIT;
                    if (Vad->u.VadFlags.VadType == VadImageMap)
                        Protect = MmProtectToValue[MiGetImageProtoPteProtection(Vad->ControlArea, ProtoPte)];
                    else
                        Protect = MmProtectToValue[Vad->u.VadFlags.Protection];
                }

                /* We should re-lock the working set */
            }
        }
        else if (Vad->u.VadFlags.MemCommit)
        {
            /* This is committed memory */
            State = MEM_COMMIT;

            /* Convert the protection */
            Protect = MmProtectToValue[Vad->u.VadFlags.Protection];
        }
    }

    /* Return the protection code */
    *ReturnedProtect = Protect;
    return State;
}

NTSTATUS
NTAPI
MiQueryMemoryBasicInformation(IN HANDLE ProcessHandle,
                              IN PVOID BaseAddress,
                              OUT PVOID MemoryInformation,
                              IN SIZE_T MemoryInformationLength,
                              OUT PSIZE_T ReturnLength)
{
    PEPROCESS TargetProcess;
    NTSTATUS Status = STATUS_SUCCESS;
    PMMVAD Vad = NULL;
    PVOID Address, NextAddress;
    BOOLEAN Found = FALSE;
    ULONG NewProtect, NewState;
    ULONG_PTR BaseVpn;
    MEMORY_BASIC_INFORMATION MemoryInfo;
    KAPC_STATE ApcState;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    /* Check for illegal addresses in user-space, or the shared memory area */
    if ((BaseAddress > MM_HIGHEST_VAD_ADDRESS) ||
        (PAGE_ALIGN(BaseAddress) == (PVOID)MM_SHARED_USER_DATA_VA))
    {
        Address = PAGE_ALIGN(BaseAddress);

        /* Make up an info structure describing this range */
        MemoryInfo.BaseAddress = Address;
        MemoryInfo.AllocationProtect = PAGE_READONLY;
        MemoryInfo.Type = MEM_PRIVATE;

        /* Special case for shared data */
        if (Address == (PVOID)MM_SHARED_USER_DATA_VA)
        {
            MemoryInfo.AllocationBase = (PVOID)MM_SHARED_USER_DATA_VA;
            MemoryInfo.State = MEM_COMMIT;
            MemoryInfo.Protect = PAGE_READONLY;
            MemoryInfo.RegionSize = PAGE_SIZE;
        }
        else
        {
            MemoryInfo.AllocationBase = (PCHAR)MM_HIGHEST_VAD_ADDRESS + 1;
            MemoryInfo.State = MEM_RESERVE;
            MemoryInfo.Protect = PAGE_NOACCESS;
            MemoryInfo.RegionSize = (ULONG_PTR)MM_HIGHEST_USER_ADDRESS + 1 - (ULONG_PTR)Address;
        }

        /* Return the data, NtQueryInformation already probed it*/
        if (PreviousMode != KernelMode)
        {
            _SEH2_TRY
            {
                *(PMEMORY_BASIC_INFORMATION)MemoryInformation = MemoryInfo;
                if (ReturnLength) *ReturnLength = sizeof(MEMORY_BASIC_INFORMATION);
            }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
        }
        else
        {
            *(PMEMORY_BASIC_INFORMATION)MemoryInformation = MemoryInfo;
            if (ReturnLength) *ReturnLength = sizeof(MEMORY_BASIC_INFORMATION);
        }

        return Status;
    }

    /* Check if this is for a local or remote process */
    if (ProcessHandle == NtCurrentProcess())
    {
        TargetProcess = PsGetCurrentProcess();
    }
    else
    {
        /* Reference the target process */
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_QUERY_INFORMATION,
                                           PsProcessType,
                                           ExGetPreviousMode(),
                                           (PVOID*)&TargetProcess,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;

        /* Attach to it now */
        KeStackAttachProcess(&TargetProcess->Pcb, &ApcState);
    }

    /* Lock the address space and make sure the process isn't already dead */
    MmLockAddressSpace(&TargetProcess->Vm);
    if (TargetProcess->VmDeleted)
    {
        /* Unlock the address space of the process */
        MmUnlockAddressSpace(&TargetProcess->Vm);

        /* Check if we were attached */
        if (ProcessHandle != NtCurrentProcess())
        {
            /* Detach and dereference the process */
            KeUnstackDetachProcess(&ApcState);
            ObDereferenceObject(TargetProcess);
        }

        /* Bail out */
        DPRINT1("Process is dying\n");
        return STATUS_PROCESS_IS_TERMINATING;
    }

    /* Loop the VADs */
    ASSERT(TargetProcess->VadRoot.NumberGenericTableElements);
    if (TargetProcess->VadRoot.NumberGenericTableElements)
    {
        /* Scan on the right */
        Vad = (PMMVAD)TargetProcess->VadRoot.BalancedRoot.RightChild;
        BaseVpn = (ULONG_PTR)BaseAddress >> PAGE_SHIFT;
        while (Vad)
        {
            /* Check if this VAD covers the allocation range */
            if ((BaseVpn >= Vad->StartingVpn) &&
                (BaseVpn <= Vad->EndingVpn))
            {
                /* We're done */
                Found = TRUE;
                break;
            }

            /* Check if this VAD is too high */
            if (BaseVpn < Vad->StartingVpn)
            {
                /* Stop if there is no left child */
                if (!Vad->LeftChild) break;

                /* Search on the left next */
                Vad = Vad->LeftChild;
            }
            else
            {
                /* Then this VAD is too low, keep searching on the right */
                ASSERT(BaseVpn > Vad->EndingVpn);

                /* Stop if there is no right child */
                if (!Vad->RightChild) break;

                /* Search on the right next */
                Vad = Vad->RightChild;
            }
        }
    }

    /* Was a VAD found? */
    if (!Found)
    {
        Address = PAGE_ALIGN(BaseAddress);

        /* Calculate region size */
        if (Vad)
        {
            if (Vad->StartingVpn >= BaseVpn)
            {
                /* Region size is the free space till the start of that VAD */
                MemoryInfo.RegionSize = (ULONG_PTR)(Vad->StartingVpn << PAGE_SHIFT) - (ULONG_PTR)Address;
            }
            else
            {
                /* Get the next VAD */
                Vad = (PMMVAD)MiGetNextNode((PMMADDRESS_NODE)Vad);
                if (Vad)
                {
                    /* Region size is the free space till the start of that VAD */
                    MemoryInfo.RegionSize = (ULONG_PTR)(Vad->StartingVpn << PAGE_SHIFT) - (ULONG_PTR)Address;
                }
                else
                {
                    /* Maximum possible region size with that base address */
                    MemoryInfo.RegionSize = (PCHAR)MM_HIGHEST_VAD_ADDRESS + 1 - (PCHAR)Address;
                }
            }
        }
        else
        {
            /* Maximum possible region size with that base address */
            MemoryInfo.RegionSize = (PCHAR)MM_HIGHEST_VAD_ADDRESS + 1 - (PCHAR)Address;
        }

        /* Unlock the address space of the process */
        MmUnlockAddressSpace(&TargetProcess->Vm);

        /* Check if we were attached */
        if (ProcessHandle != NtCurrentProcess())
        {
            /* Detach and dereference the process */
            KeUnstackDetachProcess(&ApcState);
            ObDereferenceObject(TargetProcess);
        }

        /* Build the rest of the initial information block */
        MemoryInfo.BaseAddress = Address;
        MemoryInfo.AllocationBase = NULL;
        MemoryInfo.AllocationProtect = 0;
        MemoryInfo.State = MEM_FREE;
        MemoryInfo.Protect = PAGE_NOACCESS;
        MemoryInfo.Type = 0;

        /* Return the data, NtQueryInformation already probed it*/
        if (PreviousMode != KernelMode)
        {
            _SEH2_TRY
            {
                *(PMEMORY_BASIC_INFORMATION)MemoryInformation = MemoryInfo;
                if (ReturnLength) *ReturnLength = sizeof(MEMORY_BASIC_INFORMATION);
            }
             _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
        }
        else
        {
            *(PMEMORY_BASIC_INFORMATION)MemoryInformation = MemoryInfo;
            if (ReturnLength) *ReturnLength = sizeof(MEMORY_BASIC_INFORMATION);
        }

        return Status;
    }

    /* Set the correct memory type based on what kind of VAD this is */
    if ((Vad->u.VadFlags.PrivateMemory) ||
        (Vad->u.VadFlags.VadType == VadRotatePhysical))
    {
        MemoryInfo.Type = MEM_PRIVATE;
    }
    else if (Vad->u.VadFlags.VadType == VadImageMap)
    {
        MemoryInfo.Type = MEM_IMAGE;
    }
    else
    {
        MemoryInfo.Type = MEM_MAPPED;
    }

    /* Build the initial information block */
    Address = PAGE_ALIGN(BaseAddress);
    MemoryInfo.BaseAddress = Address;
    MemoryInfo.AllocationBase = (PVOID)(Vad->StartingVpn << PAGE_SHIFT);
    MemoryInfo.AllocationProtect = MmProtectToValue[Vad->u.VadFlags.Protection];

    /* Acquire the working set lock (shared is enough) */
    MiLockProcessWorkingSetShared(TargetProcess, PsGetCurrentThread());

    /* Find the largest chunk of memory which has the same state and protection mask */
    MemoryInfo.State = MiQueryAddressState(Address,
                                           Vad,
                                           TargetProcess,
                                           &MemoryInfo.Protect,
                                           &NextAddress);
    Address = NextAddress;
    while (((ULONG_PTR)Address >> PAGE_SHIFT) <= Vad->EndingVpn)
    {
        /* Keep going unless the state or protection mask changed */
        NewState = MiQueryAddressState(Address, Vad, TargetProcess, &NewProtect, &NextAddress);
        if ((NewState != MemoryInfo.State) || (NewProtect != MemoryInfo.Protect)) break;
        Address = NextAddress;
    }

    /* Release the working set lock */
    MiUnlockProcessWorkingSetShared(TargetProcess, PsGetCurrentThread());

    /* Check if we went outside of the VAD */
    if (((ULONG_PTR)Address >> PAGE_SHIFT) > Vad->EndingVpn)
    {
        /* Set the end of the VAD as the end address */
        Address = (PVOID)((Vad->EndingVpn + 1) << PAGE_SHIFT);
    }

    /* Now that we know the last VA address, calculate the region size */
    MemoryInfo.RegionSize = ((ULONG_PTR)Address - (ULONG_PTR)MemoryInfo.BaseAddress);

    /* Unlock the address space of the process */
    MmUnlockAddressSpace(&TargetProcess->Vm);

    /* Check if we were attached */
    if (ProcessHandle != NtCurrentProcess())
    {
        /* Detach and dereference the process */
        KeUnstackDetachProcess(&ApcState);
        ObDereferenceObject(TargetProcess);
    }

    /* Return the data, NtQueryInformation already probed it */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            *(PMEMORY_BASIC_INFORMATION)MemoryInformation = MemoryInfo;
            if (ReturnLength) *ReturnLength = sizeof(MEMORY_BASIC_INFORMATION);
        }
         _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        *(PMEMORY_BASIC_INFORMATION)MemoryInformation = MemoryInfo;
        if (ReturnLength) *ReturnLength = sizeof(MEMORY_BASIC_INFORMATION);
    }

    /* All went well */
    DPRINT("Base: %p AllocBase: %p AllocProtect: %lx Protect: %lx "
            "State: %lx Type: %lx Size: %lx\n",
            MemoryInfo.BaseAddress, MemoryInfo.AllocationBase,
            MemoryInfo.AllocationProtect, MemoryInfo.Protect,
            MemoryInfo.State, MemoryInfo.Type, MemoryInfo.RegionSize);

    return Status;
}

BOOLEAN
NTAPI
MiIsEntireRangeCommitted(IN ULONG_PTR StartingAddress,
                         IN ULONG_PTR EndingAddress,
                         IN PMMVAD Vad,
                         IN PEPROCESS Process)
{
    PMMPTE PointerPte, LastPte;
    PMMPDE PointerPde;
    BOOLEAN OnPdeBoundary = TRUE;
#if _MI_PAGING_LEVELS >= 3
    PMMPPE PointerPpe;
    BOOLEAN OnPpeBoundary = TRUE;
#if _MI_PAGING_LEVELS == 4
    PMMPXE PointerPxe;
    BOOLEAN OnPxeBoundary = TRUE;
#endif
#endif

    PAGED_CODE();

    /* Check that we hols the right locks */
    ASSERT(PsGetCurrentThread()->OwnsProcessWorkingSetExclusive || PsGetCurrentThread()->OwnsProcessWorkingSetShared);

    /* Get the PTE addresses */
    PointerPte = MiAddressToPte(StartingAddress);
    LastPte = MiAddressToPte(EndingAddress);

    /* Loop all the PTEs */
    while (PointerPte <= LastPte)
    {
#if _MI_PAGING_LEVELS == 4
        /* Check for new PXE boundary */
        if (OnPxeBoundary)
        {
            PointerPxe = MiPteToPxe(PointerPte);

            /* Check that this loop is sane */
            ASSERT(OnPpeBoundary);
            ASSERT(OnPdeBoundary);

            if (PointerPxe->u.Long != 0)
            {
                /* Make it valid if needed */
                if (PointerPxe->u.Hard.Valid == 0)
                    MiMakeSystemAddressValid(MiPteToPpe(PointerPte), Process);
            }
            else
            {
                /* Is the entire VAD committed? If not, fail */
                if (!Vad->u.VadFlags.MemCommit) return FALSE;

                PointerPxe++;
                PointerPte = MiPxeToPte(PointerPte);
                continue;
            }
        }
#endif

#if _MI_PAGING_LEVELS >= 3
        /* Check for new PPE boundary */
        if (OnPpeBoundary)
        {
            PointerPpe = MiPteToPpe(PointerPte);

            /* Check that this loop is sane */
            ASSERT(OnPdeBoundary);

            if (PointerPpe->u.Long != 0)
            {
                /* Make it valid if needed */
                if (PointerPpe->u.Hard.Valid == 0)
                    MiMakeSystemAddressValid(MiPteToPde(PointerPte), Process);
            }
            else
            {
                /* Is the entire VAD committed? If not, fail */
                if (!Vad->u.VadFlags.MemCommit) return FALSE;

                PointerPpe++;
                PointerPte = MiPpeToPte(PointerPpe);
#if _MI_PAGING_LEVELS == 4
                OnPxeBoundary = MiIsPteOnPxeBoundary(PointerPte);
#endif
                continue;
            }
        }
#endif
        /* Check if we've hit a new PDE boundary */
        if (OnPdeBoundary)
        {
            /* Is this PDE demand zero? */
            PointerPde = MiPteToPde(PointerPte);
            if (PointerPde->u.Long != 0)
            {
                /* It isn't -- is it valid? */
                if (PointerPde->u.Hard.Valid == 0)
                {
                    /* Nope, fault it in */
                    MiMakeSystemAddressValid(PointerPte, Process);
                }
            }
            else
            {
                /* Is the entire VAD committed? If not, fail */
                if (!Vad->u.VadFlags.MemCommit) return FALSE;

                /* The PTE was already valid, so move to the next one */
                PointerPde++;
                PointerPte = MiPdeToPte(PointerPde);
#if _MI_PAGING_LEVELS >= 3
                OnPpeBoundary = MiIsPteOnPpeBoundary(PointerPte);
#if _MI_PAGING_LEVELS == 4
                OnPxeBoundary = MiIsPteOnPxeBoundary(PointerPte);
#endif
#endif

                /* New loop iteration with our new, on-boundary PTE. */
                continue;
            }
        }

        /* Is the PTE demand zero? */
        if (PointerPte->u.Long == 0)
        {
            /* Is the entire VAD committed? If not, fail */
            if (!Vad->u.VadFlags.MemCommit) return FALSE;
        }
        else
        {
            /* It isn't -- is it a decommited, invalid, or faulted PTE? */
            if ((PointerPte->u.Soft.Protection == MM_DECOMMIT) &&
                (PointerPte->u.Hard.Valid == 0) &&
                ((PointerPte->u.Soft.Prototype == 0) ||
                 (PointerPte->u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED)))
            {
                /* Then part of the range is decommitted, so fail */
                return FALSE;
            }
        }

        /* Move to the next PTE */
        PointerPte++;
        OnPdeBoundary = MiIsPteOnPdeBoundary(PointerPte);
#if _MI_PAGING_LEVELS >= 3
        OnPpeBoundary = MiIsPteOnPpeBoundary(PointerPte);
#if _MI_PAGING_LEVELS == 4
        OnPxeBoundary = MiIsPteOnPxeBoundary(PointerPte);
#endif
#endif
    }

    /* All PTEs seem valid, and no VAD checks failed, the range is okay */
    return TRUE;
}

/**
 * @brief Changes the protection of a private user PTE.
 *
 * @param[in] Process
 * Current process, its working set locked.
 *
 * @param[in] Vad
 * VAD that contains the page.
 *
 * @param[in] PointerPte
 * PTE to change, neither zero nor in prototype format.
 *
 * @param[in] ProtectionMask
 * New protection mask.
 */
static
VOID
MiSetProtectionOnPrivatePte(
    _In_ PEPROCESS Process,
    _In_ PMMVAD Vad,
    _In_ PMMPTE PointerPte,
    _In_ ULONG ProtectionMask)
{
    MMPTE PteContents;
    PMMPFN Pfn1;
    KIRQL OldIrql;

    PteContents = *PointerPte;
    if (PteContents.u.Hard.Valid == 1)
    {
        Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(&PteContents));
        ASSERT(Pfn1->u3.e1.PrototypePte == 0);

        /* Check if the page should not be accessible at all */
        if ((ProtectionMask == MM_NOACCESS) ||
            ((ProtectionMask & MM_PROTECT_SPECIAL) == MM_GUARDPAGE))
        {
            OldIrql = MiAcquirePfnLock();

            /* Mark the PTE as transition and change its protection */
            PteContents.u.Hard.Valid = 0;
            PteContents.u.Soft.Transition = 1;
            PteContents.u.Trans.Protection = ProtectionMask;

            /* Paging the page out must not bring the old protection back */
            Pfn1->OriginalPte.u.Soft.Protection = ProtectionMask;

            /* An inaccessible page is not part of the working set */
            if (Pfn1->u1.WsIndex != 0)
                MiRemoveFromWorkingSetList(&Process->Vm, MiPteToAddress(PointerPte));

            /* Decrease PFN share count and write the PTE */
            MiDecrementShareCount(Pfn1, PFN_FROM_PTE(&PteContents));
            MI_WRITE_INVALID_PTE(PointerPte, PteContents);
            KeInvalidateTlbEntry(MiPteToAddress(PointerPte));

            MiReleasePfnLock(OldIrql);
        }
        else
        {
            /* Write the protection mask and write it with a TLB flush */
            Pfn1->OriginalPte.u.Soft.Protection = ProtectionMask;
            MiFlushTbAndCapture(Vad,
                                PointerPte,
                                ProtectionMask,
                                Pfn1,
                                TRUE);
        }
    }
    else if (PteContents.u.Soft.Transition)
    {
        OldIrql = MiAcquirePfnLock();

        /* The page may have been repurposed while we were not holding the PFN lock */
        PteContents = *PointerPte;
        if (PteContents.u.Soft.Transition)
        {
            Pfn1 = MiGetPfnEntry(PteContents.u.Trans.PageFrameNumber);
            Pfn1->OriginalPte.u.Soft.Protection = ProtectionMask;
        }

        /* Transition, paged out or demand zero, the protection field is the same */
        PteContents.u.Soft.Protection = ProtectionMask;
        MI_WRITE_INVALID_PTE(PointerPte, PteContents);
        MiReleasePfnLock(OldIrql);
    }
    else
    {
        ASSERT(PteContents.u.Soft.Prototype == 0);

        /* The PTE is paged out or demand-zero, just update the protection mask */
        PteContents.u.Soft.Protection = ProtectionMask;
        MI_WRITE_INVALID_PTE(PointerPte, PteContents);
        ASSERT(PointerPte->u.Long != 0);
    }
}

/**
 * @brief Changes the protection of pages in a section view.
 *
 * @param[in] Process
 * Current process, its address space locked.
 *
 * @param[in] Vad
 * View that contains the range.
 *
 * @param[in] StartingAddress
 * First page of the range.
 *
 * @param[in] EndingAddress
 * Last address of the range.
 *
 * @param[in] NewAccessProtection
 * New page protection, already validated against the view.
 *
 * @param[out] OldProtect
 * Receives the protection of the first page before the change.
 *
 * @return STATUS_NOT_COMMITTED if the range has pages that are not part of the section.
 */
static
NTSTATUS
MiSetProtectionOnSectionView(
    _In_ PEPROCESS Process,
    _In_ PMMVAD Vad,
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress,
    _In_ ULONG NewAccessProtection,
    _Out_ PULONG OldProtect)
{
    PETHREAD Thread = PsGetCurrentThread();
    PCONTROL_AREA ControlArea = Vad->ControlArea;
    BOOLEAN Image = (BOOLEAN)ControlArea->u.Flags.Image;
    PMMPTE PointerPte, LastPte, ProtoPte;
    ULONG_PTR Vpn;
    PMMPDE PointerPde;
    MMPTE PteContents, TempPte;
    ULONG CopyMask, PrivateMask, ViewMask;
    PVOID Address;
    KIRQL OldIrql;

    /* File data always exists, images and paging file sections may have holes */
    if (Image || !ControlArea->FilePointer)
    {
        for (Vpn = StartingAddress >> PAGE_SHIFT; Vpn <= (EndingAddress >> PAGE_SHIFT); Vpn++)
        {
            /* Prototype PTEs of a large reserved section are not contiguous past a chunk */
            ProtoPte = MI_GET_PROTOTYPE_PTE_FOR_VPN(Vad, Vpn);
            if (!ProtoPte || (ProtoPte->u.Long == 0))
                return STATUS_NOT_COMMITTED;
        }
    }

    /* Writes to pages still shared through a copy on write view make a private copy */
    if ((Vad->u.VadFlags.Protection & MM_WRITECOPY) == MM_WRITECOPY)
    {
        if (NewAccessProtection & PAGE_READWRITE)
            NewAccessProtection = (NewAccessProtection & ~PAGE_READWRITE) | PAGE_WRITECOPY;
        if (NewAccessProtection & PAGE_EXECUTE_READWRITE)
            NewAccessProtection = (NewAccessProtection & ~PAGE_EXECUTE_READWRITE) | PAGE_EXECUTE_WRITECOPY;
    }

    CopyMask = MiMakeProtectionMask(NewAccessProtection);
    ASSERT(CopyMask != MM_INVALID_PROTECTION);

    /* Pages that were already copied are plain writable */
    PrivateMask = CopyMask;
    if ((PrivateMask & MM_WRITECOPY) == MM_WRITECOPY)
        PrivateMask &= ~MM_READONLY;

    MiLockProcessWorkingSetUnsafe(Process, Thread);

    PointerPde = MiAddressToPde(StartingAddress);
    PointerPte = MiAddressToPte(StartingAddress);
    LastPte = MiAddressToPte(EndingAddress);
    MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);

    if (PointerPte->u.Long != 0)
    {
        *OldProtect = MiGetPageProtection(PointerPte);
        MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
    }
    else if (Image)
    {
        ProtoPte = MI_GET_PROTOTYPE_PTE_FOR_VPN(Vad, StartingAddress >> PAGE_SHIFT);
        *OldProtect = MmProtectToValue[MiGetImageProtoPteProtection(ControlArea, ProtoPte)];
    }
    else
    {
        *OldProtect = MmProtectToValue[Vad->u.VadFlags.Protection];
    }

    while (PointerPte <= LastPte)
    {
        if (MiIsPteOnPdeBoundary(PointerPte))
        {
            PointerPde = MiPteToPde(PointerPte);
            MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
        }

        Address = MiPteToAddress(PointerPte);
        ProtoPte = MI_GET_PROTOTYPE_PTE_FOR_VPN(Vad, (ULONG_PTR)Address >> PAGE_SHIFT);
        ViewMask = Image ? MiGetImageProtoPteProtection(ControlArea, ProtoPte) : MM_NOACCESS;

        /* Shared writable image sections are written in place */
        TempPte = PrototypePte;
        if ((ViewMask & MM_WRITECOPY) == MM_READWRITE)
            TempPte.u.Soft.Protection = PrivateMask;
        else
            TempPte.u.Soft.Protection = CopyMask;

        PteContents = *PointerPte;
        if (PteContents.u.Long == 0)
        {
            MiIncrementPageTableReferences(Address);
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        }
        else if ((PteContents.u.Hard.Valid == 0) && (PteContents.u.Soft.Prototype == 1))
        {
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        }
        else if ((PteContents.u.Hard.Valid == 1) &&
                 (MiGetPfnEntry(PFN_FROM_PTE(&PteContents))->u3.e1.PrototypePte == 1))
        {
            /* A shared page has no room for its own protection, fault it in again */
            OldIrql = MiAcquirePfnLock();
            MiDeletePte(PointerPte, Address, Process, ProtoPte);
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
            MiReleasePfnLock(OldIrql);
        }
        else
        {
            MiSetProtectionOnPrivatePte(Process, Vad, PointerPte, PrivateMask);
        }

        PointerPte++;
    }

    MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
MiProtectVirtualMemory(IN PEPROCESS Process,
                       IN OUT PVOID *BaseAddress,
                       IN OUT PSIZE_T NumberOfBytesToProtect,
                       IN ULONG NewAccessProtection,
                       OUT PULONG OldAccessProtection OPTIONAL)
{
    PMMVAD Vad;
    PMMSUPPORT AddressSpace;
    ULONG_PTR StartingAddress, EndingAddress;
    PMMPTE PointerPte, LastPte;
    PMMPDE PointerPde;
    MMPTE PteContents;
    ULONG ProtectionMask, OldProtect, CompatibleMask;
    BOOLEAN Committed;
    NTSTATUS Status = STATUS_SUCCESS;
    PETHREAD Thread = PsGetCurrentThread();
    TABLE_SEARCH_RESULT Result;

    /* We must be attached */
    ASSERT(Process == PsGetCurrentProcess());

    /* Calculate base address for the VAD */
    StartingAddress = (ULONG_PTR)PAGE_ALIGN((*BaseAddress));
    EndingAddress = (((ULONG_PTR)*BaseAddress + *NumberOfBytesToProtect - 1) | (PAGE_SIZE - 1));

    /* Calculate the protection mask and make sure it's valid */
    ProtectionMask = MiMakeProtectionMask(NewAccessProtection);
    if (ProtectionMask == MM_INVALID_PROTECTION)
    {
        DPRINT1("Invalid protection mask\n");
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    /* Lock the address space and make sure the process isn't already dead */
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);
    if (Process->VmDeleted)
    {
        DPRINT1("Process is dying\n");
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto FailPath;
    }

    /* Get the VAD for this address range, and make sure it exists */
    Result = MiCheckForConflictingNode(StartingAddress >> PAGE_SHIFT,
                                       EndingAddress >> PAGE_SHIFT,
                                       &Process->VadRoot,
                                       (PMMADDRESS_NODE*)&Vad);
    if (Result != TableFoundNode)
    {
        DPRINT("Could not find a VAD for this allocation\n");
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    /* Make sure the address is within this VAD's boundaries */
    if ((((ULONG_PTR)StartingAddress >> PAGE_SHIFT) < Vad->StartingVpn) ||
        (((ULONG_PTR)EndingAddress >> PAGE_SHIFT) > Vad->EndingVpn))
    {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    /* These kinds of VADs are not supported atm, and a rotate view keeps the protection it was made with */
    if ((Vad->u.VadFlags.VadType == VadAwe) ||
        (Vad->u.VadFlags.VadType == VadDevicePhysicalMemory) ||
        (Vad->u.VadFlags.VadType == VadLargePages) ||
        (Vad->u.VadFlags.VadType == VadRotatePhysical))
    {
        DPRINT1("Illegal VAD for attempting to set protection\n");
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    /* A VAD that cannot change, or holds a range for a driver, says what is allowed */
    if ((Vad->u.VadFlags.NoChange == 1) ||
        (Vad->u2.VadFlags2.OneSecured) ||
        (Vad->u2.VadFlags2.MultipleSecured))
    {
        Status = MiCheckSecuredVad(Vad,
                                   (PVOID)StartingAddress,
                                   EndingAddress - StartingAddress + 1,
                                   ProtectionMask);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Trying to change protection of a secured VAD\n");
            goto FailPath;
        }
    }

    /* Is this section, or private memory? */
    if (Vad->u.VadFlags.PrivateMemory == 0)
    {
        /* Not yet supported */
        if (Vad->u.VadFlags.VadType == VadLargePageSection)
        {
            DPRINT1("Illegal VAD for attempting to set protection\n");
            Status = STATUS_CONFLICTING_ADDRESSES;
            goto FailPath;
        }

        /* Not valid on section files */
        if (NewAccessProtection & (PAGE_NOCACHE | PAGE_WRITECOMBINE))
        {
            /* Fail */
            DPRINT1("Invalid protection flags for section\n");
            Status = STATUS_INVALID_PARAMETER_4;
            goto FailPath;
        }

        /* Data views cannot give more access than they were mapped with */
        CompatibleMask = MmCompatibleProtectionMask[Vad->u.VadFlags.Protection & MM_PROTECT_ACCESS] | PAGE_GUARD;
        if (!Vad->ControlArea->u.Flags.Image &&
            ((NewAccessProtection | CompatibleMask) != CompatibleMask))
        {
            Status = STATUS_SECTION_PROTECTION;
            goto FailPath;
        }

        Status = MiSetProtectionOnSectionView(Process,
                                              Vad,
                                              StartingAddress,
                                              EndingAddress,
                                              NewAccessProtection,
                                              &OldProtect);
        if (!NT_SUCCESS(Status))
            goto FailPath;
    }
    else
    {
        /* Private memory, check protection flags */
        if ((NewAccessProtection & PAGE_WRITECOPY) ||
            (NewAccessProtection & PAGE_EXECUTE_WRITECOPY))
        {
            DPRINT1("Invalid protection flags for private memory\n");
            Status = STATUS_INVALID_PARAMETER_4;
            goto FailPath;
        }

        /* Lock the working set */
        MiLockProcessWorkingSetUnsafe(Process, Thread);

        /* Check if all pages in this range are committed */
        Committed = MiIsEntireRangeCommitted(StartingAddress,
                                             EndingAddress,
                                             Vad,
                                             Process);
        if (!Committed)
        {
            /* Fail */
            DPRINT1("The entire range is not committed\n");
            Status = STATUS_NOT_COMMITTED;
            MiUnlockProcessWorkingSetUnsafe(Process, Thread);
            goto FailPath;
        }

        /* Compute starting and ending PTE and PDE addresses */
        PointerPde = MiAddressToPde(StartingAddress);
        PointerPte = MiAddressToPte(StartingAddress);
        LastPte = MiAddressToPte(EndingAddress);

        /* Make this PDE valid */
        MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);

        /* Save protection of the first page */
        if (PointerPte->u.Long != 0)
        {
            /* Capture the page protection and make the PDE valid */
            OldProtect = MiGetPageProtection(PointerPte);
            MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
        }
        else
        {
            /* Grab the old protection from the VAD itself */
            OldProtect = MmProtectToValue[Vad->u.VadFlags.Protection];
        }

        /* Loop all the PTEs now */
        while (PointerPte <= LastPte)
        {
            /* Check if we've crossed a PDE boundary and make the new PDE valid too */
            if (MiIsPteOnPdeBoundary(PointerPte))
            {
                PointerPde = MiPteToPde(PointerPte);
                MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
            }

            /* Capture the PTE and check if it was empty */
            PteContents = *PointerPte;
            if (PteContents.u.Long == 0)
            {
                /* This used to be a zero PTE and it no longer is, so we must add a
                   reference to the pagetable. */
                MiIncrementPageTableReferences(MiPteToAddress(PointerPte));
            }

            MiSetProtectionOnPrivatePte(Process, Vad, PointerPte, ProtectionMask);

            /* Move to the next PTE */
            PointerPte++;
        }

        /* Unlock the working set */
        MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    }

    /* Unlock the address space */
    MmUnlockAddressSpace(AddressSpace);

    /* Return parameters and success */
    *NumberOfBytesToProtect = EndingAddress - StartingAddress + 1;
    *BaseAddress = (PVOID)StartingAddress;
    *OldAccessProtection = OldProtect;
    return STATUS_SUCCESS;

FailPath:
    /* Unlock the address space and return the failure code */
    MmUnlockAddressSpace(AddressSpace);
    return Status;
}

VOID
NTAPI
MiMakePdeExistAndMakeValid(IN PMMPDE PointerPde,
                           IN PEPROCESS TargetProcess,
                           IN KIRQL OldIrql)
{
   PMMPTE PointerPte;
#if _MI_PAGING_LEVELS >= 3
   PMMPPE PointerPpe = MiPdeToPpe(PointerPde);
#if _MI_PAGING_LEVELS == 4
   PMMPXE PointerPxe = MiPdeToPxe(PointerPde);
#endif
#endif

   //
   // Sanity checks. The latter is because we only use this function with the
   // PFN lock not held, so it may go away in the future.
   //
   ASSERT(KeAreAllApcsDisabled() == TRUE);
   ASSERT(OldIrql == MM_NOIRQL);

   //
   // If everything is already valid, there is nothing to do.
   //
   if (
#if _MI_PAGING_LEVELS == 4
       (PointerPxe->u.Hard.Valid) &&
#endif
#if _MI_PAGING_LEVELS >= 3
       (PointerPpe->u.Hard.Valid) &&
#endif
       (PointerPde->u.Hard.Valid))
   {
       return;
   }

   //
   // At least something is invalid, so begin by getting the PTE for the PDE itself
   // and then lookup each additional level. We must do it in this precise order
   // because the pagfault.c code (as well as in Windows) depends that the next
   // level up (higher) must be valid when faulting a lower level
   //
   PointerPte = MiPteToAddress(PointerPde);
   do
   {
       //
       // Make sure APCs continued to be disabled
       //
       ASSERT(KeAreAllApcsDisabled() == TRUE);

#if _MI_PAGING_LEVELS == 4
       //
       // First, make the PXE valid if needed
       //
       if (!PointerPxe->u.Hard.Valid)
       {
           MiMakeSystemAddressValid(PointerPpe, TargetProcess);
           ASSERT(PointerPxe->u.Hard.Valid == 1);
       }
#endif

#if _MI_PAGING_LEVELS >= 3
       //
       // Next, the PPE
       //
       if (!PointerPpe->u.Hard.Valid)
       {
           MiMakeSystemAddressValid(PointerPde, TargetProcess);
           ASSERT(PointerPpe->u.Hard.Valid == 1);
       }
#endif

       //
       // And finally, make the PDE itself valid.
       //
       MiMakeSystemAddressValid(PointerPte, TargetProcess);

       /* Do not increment Page table refcount here for the PDE, this must be managed by caller */

       //
       // This should've worked the first time so the loop is really just for
       // show -- ASSERT that we're actually NOT going to be looping.
       //
       ASSERT(PointerPde->u.Hard.Valid == 1);
   } while (
#if _MI_PAGING_LEVELS == 4
        !PointerPxe->u.Hard.Valid ||
#endif
#if _MI_PAGING_LEVELS >= 3
        !PointerPpe->u.Hard.Valid ||
#endif
        !PointerPde->u.Hard.Valid);
}

VOID
NTAPI
MiProcessValidPteList(IN PMMPTE *ValidPteList,
                      IN ULONG Count)
{
    KIRQL OldIrql;
    ULONG i;
    MMPTE TempPte;
    PFN_NUMBER PageFrameIndex;
    PMMPFN Pfn1, Pfn2;

    //
    // Acquire the PFN lock and loop all the PTEs in the list
    //
    OldIrql = MiAcquirePfnLock();
    for (i = 0; i != Count; i++)
    {
        //
        // The PTE must currently be valid
        //
        TempPte = *ValidPteList[i];
        ASSERT(TempPte.u.Hard.Valid == 1);

        //
        // Get the PFN entry for the page itself, and then for its page table
        //
        PageFrameIndex = PFN_FROM_PTE(&TempPte);
        Pfn1 = MiGetPfnEntry(PageFrameIndex);
        Pfn2 = MiGetPfnEntry(Pfn1->u4.PteFrame);

        /* Leave the working set first */
        if (Pfn1->u1.WsIndex != 0)
            MiRemoveFromWorkingSetList(&PsGetCurrentProcess()->Vm, MiPteToAddress(ValidPteList[i]));

        //
        // Decrement the share count on the page table, and then on the page
        // itself
        //
        MiDecrementShareCount(Pfn2, Pfn1->u4.PteFrame);
        MI_SET_PFN_DELETED(Pfn1);
        MiDecrementShareCount(Pfn1, PageFrameIndex);

        //
        // Make the page decommitted
        //
        MI_WRITE_INVALID_PTE(ValidPteList[i], MmDecommittedPte);
    }

    //
    // All the PTEs have been dereferenced and made invalid, flush the TLB now
    // and then release the PFN lock
    //
    KeFlushProcessTb();
    MiReleasePfnLock(OldIrql);
}

ULONG
NTAPI
MiDecommitPages(IN PVOID StartingAddress,
                IN PMMPTE EndingPte,
                IN PEPROCESS Process,
                IN PMMVAD Vad)
{
    PMMPTE PointerPte, CommitPte = NULL;
    PMMPDE PointerPde;
    ULONG CommitReduction = 0;
    PMMPTE ValidPteList[256];
    ULONG PteCount = 0;
    PMMPFN Pfn1;
    MMPTE PteContents;
    PETHREAD CurrentThread = PsGetCurrentThread();

    //
    // Get the PTE and PTE for the address, and lock the working set
    // If this was a VAD for a MEM_COMMIT allocation, also figure out where the
    // commited range ends so that we can do the right accounting.
    //
    PointerPde = MiAddressToPde(StartingAddress);
    PointerPte = MiAddressToPte(StartingAddress);
    if (Vad->u.VadFlags.MemCommit) CommitPte = MiAddressToPte(Vad->EndingVpn << PAGE_SHIFT);
    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);

    //
    // Make the PDE valid, and now loop through each page's worth of data
    //
    MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
    while (PointerPte <= EndingPte)
    {
        //
        // Check if we've crossed a PDE boundary
        //
        if (MiIsPteOnPdeBoundary(PointerPte))
        {
            //
            // Get the new PDE and flush the valid PTEs we had built up until
            // now. This helps reduce the amount of TLB flushing we have to do.
            // Note that Windows does a much better job using timestamps and
            // such, and does not flush the entire TLB all the time, but right
            // now we have bigger problems to worry about than TLB flushing.
            //
            PointerPde = MiAddressToPde(StartingAddress);
            if (PteCount)
            {
                MiProcessValidPteList(ValidPteList, PteCount);
                PteCount = 0;
            }

            //
            // Make this PDE valid
            //
            MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
        }

        //
        // Read this PTE. It might be active or still demand-zero.
        //
        PteContents = *PointerPte;
        if (PteContents.u.Long)
        {
            //
            // The PTE is active. It might be valid and in a working set, or
            // it might be a prototype PTE or paged out or even in transition.
            //
            if (PointerPte->u.Long == MmDecommittedPte.u.Long)
            {
                //
                // It's already decommited, so there's nothing for us to do here
                //
                CommitReduction++;
            }
            else
            {
                //
                // Remove it from the counters, and check if it was valid or not
                //
                //Process->NumberOfPrivatePages--;
                if (PteContents.u.Hard.Valid &&
                    (Vad->u.VadFlags.VadType == VadRotatePhysical) &&
                    MiIsPteMappingForeignPage(PointerPte, &PteContents))
                {
                    KIRQL OldIrql;

                    /* A frame buffer page of a rotate view: only the mapping goes, its owner keeps the page */
                    OldIrql = MiAcquirePfnLock();
                    MI_ERASE_PTE(PointerPte);
                    MiDecrementShareCount(MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber),
                                          PointerPde->u.Hard.PageFrameNumber);
                    MI_WRITE_INVALID_PTE(PointerPte, MmDecommittedPte);
                    KeFlushProcessTb();
                    MiReleasePfnLock(OldIrql);
                }
                else if (PteContents.u.Hard.Valid)
                {
                    //
                    // It's valid. At this point make sure that it is not a ROS
                    // PFN. Also, we don't support ProtoPTEs in this code path.
                    //
                    Pfn1 = MiGetPfnEntry(PteContents.u.Hard.PageFrameNumber);
                    ASSERT(Pfn1->u3.e1.PrototypePte == FALSE);

                    //
                    // Flush any pending PTEs that we had not yet flushed, if our
                    // list has gotten too big, then add this PTE to the flush list.
                    //
                    if (PteCount == 256)
                    {
                        MiProcessValidPteList(ValidPteList, PteCount);
                        PteCount = 0;
                    }
                    ValidPteList[PteCount++] = PointerPte;
                }
                else
                {
                    //
                    // We do not support prototype PTEs at the moment
                    //
                    ASSERT(PteContents.u.Soft.Prototype == 0);

                    /* A page in transition or paged out goes away with its paging file copy */
                    if (PteContents.u.Soft.Transition ||
                        (PteContents.u.Soft.PageFileHigh != 0))
                    {
                        KIRQL OldIrql = MiAcquirePfnLock();
                        MiDeletePte(PointerPte, StartingAddress, Process, NULL);
                        MiReleasePfnLock(OldIrql);
                    }

                    //
                    // Otherwise it is still a demand zero PTE, in which case we
                    // undo the accounting we did earlier and simply make the page
                    // decommitted.
                    //
                    //Process->NumberOfPrivatePages++;
                    MI_WRITE_INVALID_PTE(PointerPte, MmDecommittedPte);
                }
            }
        }
        else
        {
            //
            // This used to be a zero PTE and it no longer is, so we must add a
            // reference to the pagetable.
            //
            MiIncrementPageTableReferences(StartingAddress);

            //
            // Next, we account for decommitted PTEs and make the PTE as such
            //
            if (PointerPte > CommitPte) CommitReduction++;
            MI_WRITE_INVALID_PTE(PointerPte, MmDecommittedPte);
        }

        //
        // Move to the next PTE and the next address
        //
        PointerPte++;
        StartingAddress = (PVOID)((ULONG_PTR)StartingAddress + PAGE_SIZE);
    }

    //
    // Flush any dangling PTEs from the loop in the last page table, and then
    // release the working set and return the commit reduction accounting.
    //
    if (PteCount) MiProcessValidPteList(ValidPteList, PteCount);
    MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);
    return CommitReduction;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/*
 * @unimplemented
 */
PVOID
NTAPI
MmGetVirtualForPhysical(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    UNIMPLEMENTED;
    return 0;
}

/**
 * @brief Records a range of a VAD as held by a driver.
 *
 * @param[in,out] Vad
 * VAD the range belongs to.
 *
 * @param[in] StartAddress
 * First byte of the range.
 *
 * @param[in] EndAddress
 * Last byte of the range.
 *
 * @param[in] ReadOnly
 * The driver only needs the pages to stay readable.
 *
 * @param[in] NoWrite
 * The range is kept read only; such a range always gets a list entry.
 *
 * @param[in] KeepMapped
 * The view cannot be unmapped; such a range always gets a list entry.
 *
 * @return A handle for MmUnsecureVirtualMemory, NULL on failure.
 *
 * @remarks The address space of the process must be locked.
 */
static
PVOID
MiAddSecureEntry(
    _Inout_ PMMVAD_LONG Vad,
    _In_ ULONG_PTR StartAddress,
    _In_ ULONG_PTR EndAddress,
    _In_ BOOLEAN ReadOnly,
    _In_ BOOLEAN NoWrite,
    _In_ BOOLEAN KeepMapped)
{
    PMMSECURE_ENTRY Secure;

    /* The first range of a VAD lives in the VAD itself */
    if (!NoWrite && !KeepMapped && !Vad->u2.VadFlags2.OneSecured && !Vad->u2.VadFlags2.MultipleSecured)
    {
        Vad->u2.VadFlags2.OneSecured = 1;
        Vad->u2.VadFlags2.ReadOnly = ReadOnly;
        Vad->u3.Secured.StartVpn = StartAddress;
        Vad->u3.Secured.EndVpn = EndAddress;

        /* The VAD itself is the handle of this one */
        return (PVOID)((ULONG_PTR)&Vad->u2 | 1);
    }

    /* Any range after the first one needs the list */
    if (Vad->u2.VadFlags2.OneSecured)
    {
        Secure = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Secure), 'eSmM');
        if (Secure == NULL)
            return NULL;

        Secure->u2.LongFlags2 = 0;
        Secure->u2.VadFlags2.ReadOnly = Vad->u2.VadFlags2.ReadOnly;
        Secure->Vad = Vad;
        Secure->StartVpn = Vad->u3.Secured.StartVpn;
        Secure->EndVpn = Vad->u3.Secured.EndVpn;
        Secure->NoWrite = FALSE;
        Secure->KeepMapped = FALSE;

        Vad->u2.VadFlags2.OneSecured = 0;
        Vad->u2.VadFlags2.MultipleSecured = 1;
        InitializeListHead(&Vad->u3.List);
        InsertTailList(&Vad->u3.List, &Secure->List);
    }

    Secure = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Secure), 'eSmM');
    if (Secure == NULL)
        return NULL;

    Secure->u2.LongFlags2 = 0;
    Secure->u2.VadFlags2.ReadOnly = ReadOnly;
    Secure->Vad = Vad;
    Secure->StartVpn = StartAddress;
    Secure->EndVpn = EndAddress;
    Secure->NoWrite = NoWrite;
    Secure->KeepMapped = KeepMapped;

    if (!Vad->u2.VadFlags2.MultipleSecured)
    {
        Vad->u2.VadFlags2.MultipleSecured = 1;
        InitializeListHead(&Vad->u3.List);
    }
    InsertTailList(&Vad->u3.List, &Secure->List);

    return Secure;
}

/**
 * @brief Drops a list entry that was just added, when the work it guards failed.
 *
 * @remarks The address space of the process must be locked.
 */
static
VOID
MiRemoveSecureEntry(
    _Inout_ PMMSECURE_ENTRY Secure)
{
    PMMVAD_LONG Vad = Secure->Vad;

    RemoveEntryList(&Secure->List);
    ExFreePoolWithTag(Secure, 'eSmM');

    if (IsListEmpty(&Vad->u3.List))
    {
        Vad->u2.VadFlags2.MultipleSecured = 0;
        Vad->u3.Secured.StartVpn = 0;
        Vad->u3.Secured.EndVpn = 0;
    }
}

/**
 * @brief Keeps a range of user memory in place for a driver.
 *
 * @param[in] Address
 * First byte of the range.
 *
 * @param[in] Length
 * Length of the range in bytes.
 *
 * @param[in] Mode
 * PAGE_READONLY when the driver only reads the pages, PAGE_READWRITE otherwise.
 *
 * @return A handle for MmUnsecureVirtualMemory, NULL when the range cannot be held.
 *
 * @remarks Until the handle is given back, the process cannot free the range or
 * take away the access the driver asked for.
 *
 * @implemented
 */
PVOID
NTAPI
MmSecureVirtualMemory(IN PVOID Address,
                      IN SIZE_T Length,
                      IN ULONG Mode)
{
    PEPROCESS Process = PsGetCurrentProcess();
    ULONG_PTR StartAddress, EndAddress;
    PMMVAD_LONG Vad;
    PVOID Handle = NULL;

    if (Length == 0)
        return NULL;

    StartAddress = (ULONG_PTR)Address;
    EndAddress = StartAddress + Length - 1;
    if ((EndAddress < StartAddress) ||
        (EndAddress > (ULONG_PTR)MM_HIGHEST_USER_ADDRESS))
    {
        return NULL;
    }

    /* The pages have to be there with the access the driver asks for */
    _SEH2_TRY
    {
        if (Mode == PAGE_READONLY)
            ProbeForRead(Address, Length, sizeof(CHAR));
        else
            ProbeForWrite(Address, Length, sizeof(CHAR));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return NULL);
    }
    _SEH2_END;

    StartAddress = (ULONG_PTR)PAGE_ALIGN(StartAddress);
    EndAddress |= (PAGE_SIZE - 1);

    MmLockAddressSpace(&Process->Vm);

    Vad = (PMMVAD_LONG)MiLocateAddress((PVOID)StartAddress);
    if ((Vad != NULL) &&
        (Vad->u2.VadFlags2.LongVad == 1) &&
        (Vad->u.VadFlags.VadType != VadAwe) &&
        (Vad->u.VadFlags.VadType != VadDevicePhysicalMemory) &&
        (Vad->u.VadFlags.VadType != VadLargePages) &&
        ((EndAddress >> PAGE_SHIFT) <= Vad->EndingVpn))
    {
        Handle = MiAddSecureEntry(Vad,
                                  StartAddress,
                                  EndAddress,
                                  (BOOLEAN)(Mode == PAGE_READONLY),
                                  FALSE,
                                  FALSE);
    }

    MmUnlockAddressSpace(&Process->Vm);
    return Handle;
}

/**
 * @brief Makes a range of a mapped view read only and keeps it that way.
 *
 * @param[in] Process
 * Process the view is mapped in.
 *
 * @param[in] Address
 * Page aligned start of the range.
 *
 * @param[in] Size
 * Size of the range, a multiple of the page size.
 *
 * @return A handle for MmUnsecureVirtualMemory, which gives write access back,
 * or NULL when the range cannot be protected.
 *
 * @remarks The process can neither make the range writable nor unmap the
 * view until the handle is given back.
 */
PVOID
NTAPI
MmSecureVirtualMemoryAgainstWrites(
    _In_ PEPROCESS Process,
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    ULONG_PTR StartAddress = (ULONG_PTR)Address;
    ULONG_PTR EndAddress;
    PMMSECURE_ENTRY Secure = NULL;
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    PMMVAD_LONG Vad;
    PVOID Base = Address;
    SIZE_T Length = Size;
    ULONG OldProtect;
    NTSTATUS Status;

    if ((StartAddress & (PAGE_SIZE - 1)) || (Size & (PAGE_SIZE - 1)) || !Size)
        return NULL;

    EndAddress = StartAddress + Size - 1;
    if ((EndAddress < StartAddress) || (EndAddress > (ULONG_PTR)MM_HIGHEST_USER_ADDRESS))
        return NULL;

    if (PsGetCurrentProcess() != Process)
    {
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    MmLockAddressSpace(&Process->Vm);

    /* Only plain data views of a section qualify */
    Vad = (PMMVAD_LONG)MiLocateAddress(Address);
    if ((Vad != NULL) &&
        (Vad->u2.VadFlags2.LongVad == 1) &&
        (Vad->u.VadFlags.PrivateMemory == 0) &&
        (Vad->u.VadFlags.VadType == VadNone) &&
        (Vad->u.VadFlags.NoChange == 0) &&
        (Vad->ControlArea != NULL) &&
        ((EndAddress >> PAGE_SHIFT) <= Vad->EndingVpn))
    {
        Secure = MiAddSecureEntry(Vad, StartAddress, EndAddress, TRUE, TRUE, FALSE);
    }

    MmUnlockAddressSpace(&Process->Vm);

    /* The entry already refuses writable protections, so this cannot be undone in between */
    if (Secure)
    {
        Status = MiProtectVirtualMemory(Process, &Base, &Length, PAGE_READONLY, &OldProtect);
        if (!NT_SUCCESS(Status))
        {
            MmLockAddressSpace(&Process->Vm);
            MiRemoveSecureEntry(Secure);
            MmUnlockAddressSpace(&Process->Vm);
            Secure = NULL;
        }
    }

    if (Attached)
        KeUnstackDetachProcess(&ApcState);

    return Secure;
}

/**
 * @brief Keeps a mapped view of a section in place and readable.
 *
 * @param[in] Process
 * Process the view is mapped in.
 *
 * @param[in] Address
 * Page aligned start of the view.
 *
 * @param[in] Size
 * Size of the view, a multiple of the page size.
 *
 * @return A handle for MmUnsecureVirtualMemory, or NULL when the view cannot be held.
 *
 * @remarks The process can neither unmap the view nor make it inaccessible
 * until the handle is given back.
 */
PVOID
NTAPI
MmSecureVirtualMemoryAgainstUnmap(
    _In_ PEPROCESS Process,
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    ULONG_PTR StartAddress = (ULONG_PTR)Address;
    ULONG_PTR EndAddress;
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    PVOID Handle = NULL;
    PMMVAD_LONG Vad;

    if ((StartAddress & (PAGE_SIZE - 1)) || (Size & (PAGE_SIZE - 1)) || !Size)
        return NULL;

    EndAddress = StartAddress + Size - 1;
    if ((EndAddress < StartAddress) || (EndAddress > (ULONG_PTR)MM_HIGHEST_USER_ADDRESS))
        return NULL;

    if (PsGetCurrentProcess() != Process)
    {
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    MmLockAddressSpace(&Process->Vm);

    Vad = (PMMVAD_LONG)MiLocateAddress(Address);
    if ((Vad != NULL) &&
        (Vad->u2.VadFlags2.LongVad == 1) &&
        (Vad->u.VadFlags.PrivateMemory == 0) &&
        (Vad->u.VadFlags.VadType == VadNone) &&
        (Vad->ControlArea != NULL) &&
        ((EndAddress >> PAGE_SHIFT) <= Vad->EndingVpn))
    {
        Handle = MiAddSecureEntry(Vad, StartAddress, EndAddress, TRUE, FALSE, TRUE);
    }

    MmUnlockAddressSpace(&Process->Vm);

    if (Attached)
        KeUnstackDetachProcess(&ApcState);

    return Handle;
}

/**
 * @brief Gives a range of user memory back to its process.
 *
 * @param[in] SecureMem
 * Handle from MmSecureVirtualMemory.
 *
 * @remarks Runs in the process the range was held in.
 *
 * @implemented
 */
VOID
NTAPI
MmUnsecureVirtualMemory(IN PVOID SecureMem)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PMMSECURE_ENTRY Secure;
    PMMVAD_LONG Vad;
    ULONG_PTR StartAddress = 0, EndAddress = 0;
    ULONG Protection = 0;
    PVOID Base;
    SIZE_T Length;
    ULONG OldProtect;
    BOOLEAN NoWrite;

    if (SecureMem == NULL)
        return;

    MmLockAddressSpace(&Process->Vm);

    if ((ULONG_PTR)SecureMem & 1)
    {
        Vad = CONTAINING_RECORD((ULONG_PTR)SecureMem & ~(ULONG_PTR)1, MMVAD_LONG, u2);
        if (Vad->u2.VadFlags2.OneSecured)
        {
            /* The only range of the VAD was kept in the VAD */
            Vad->u2.VadFlags2.OneSecured = 0;
            Vad->u3.Secured.StartVpn = 0;
            Vad->u3.Secured.EndVpn = 0;
            MmUnlockAddressSpace(&Process->Vm);
            return;
        }

        /* A later range moved this one to the head of the list */
        ASSERT(Vad->u2.VadFlags2.MultipleSecured == 1);
        Secure = CONTAINING_RECORD(Vad->u3.List.Flink, MMSECURE_ENTRY, List);
    }
    else
    {
        Secure = SecureMem;
        Vad = Secure->Vad;
    }

    ASSERT(Vad->u2.VadFlags2.MultipleSecured == 1);

    /* A range held against writes gets the protection of its view back */
    NoWrite = Secure->NoWrite;
    if (NoWrite)
    {
        StartAddress = Secure->StartVpn;
        EndAddress = Secure->EndVpn;
        Protection = MmProtectToValue[Vad->u.VadFlags.Protection];
    }

    RemoveEntryList(&Secure->List);
    ExFreePoolWithTag(Secure, 'eSmM');

    /* The VAD is its own again once nothing is left */
    if (IsListEmpty(&Vad->u3.List))
    {
        Vad->u2.VadFlags2.MultipleSecured = 0;
        Vad->u3.Secured.StartVpn = 0;
        Vad->u3.Secured.EndVpn = 0;
    }

    MmUnlockAddressSpace(&Process->Vm);

    if (NoWrite)
    {
        Base = (PVOID)StartAddress;
        Length = EndAddress - StartAddress + 1;
        MiProtectVirtualMemory(Process, &Base, &Length, Protection, &OldProtect);
    }
}

/* A rotate that is running, faults and frees inside its view wait for it */
typedef struct _MI_ACTIVE_ROTATE
{
    LIST_ENTRY Links;
    PEPROCESS Process;
    PETHREAD Thread;
    ULONG_PTR StartingVpn;
    ULONG_PTR EndingVpn;
    LONG References;
    KEVENT Done;
} MI_ACTIVE_ROTATE, *PMI_ACTIVE_ROTATE;

static LIST_ENTRY MiActiveRotateList = { &MiActiveRotateList, &MiActiveRotateList };
static KSPIN_LOCK MiActiveRotateLock;
static volatile LONG MiActiveRotateCount;

#define TAG_ROTATE      'rRmM'
#define TAG_ROTATE_MDL  'lRmM'

static
VOID
MiDereferenceActiveRotate(
    _In_ PMI_ACTIVE_ROTATE Rotate)
{
    if (InterlockedDecrement(&Rotate->References) == 0)
        ExFreePoolWithTag(Rotate, TAG_ROTATE);
}

/**
 * @brief Finds a rotate that another thread runs on the view holding an address.
 *
 * @return A referenced rotate to hand to MiWaitForRotatingRange, or NULL.
 */
PVOID
NTAPI
MiReferenceRotatingRange(
    _In_ PEPROCESS Process,
    _In_ PVOID Address)
{
    PMI_ACTIVE_ROTATE Rotate;
    PLIST_ENTRY Entry;
    ULONG_PTR Vpn = (ULONG_PTR)Address >> PAGE_SHIFT;
    KIRQL OldIrql;

    if (MiActiveRotateCount == 0)
        return NULL;

    KeAcquireSpinLock(&MiActiveRotateLock, &OldIrql);

    for (Entry = MiActiveRotateList.Flink; Entry != &MiActiveRotateList; Entry = Entry->Flink)
    {
        Rotate = CONTAINING_RECORD(Entry, MI_ACTIVE_ROTATE, Links);
        if ((Rotate->Process == Process) &&
            (Rotate->Thread != PsGetCurrentThread()) &&
            (Vpn >= Rotate->StartingVpn) &&
            (Vpn <= Rotate->EndingVpn))
        {
            InterlockedIncrement(&Rotate->References);
            KeReleaseSpinLock(&MiActiveRotateLock, OldIrql);
            return Rotate;
        }
    }

    KeReleaseSpinLock(&MiActiveRotateLock, OldIrql);
    return NULL;
}

/**
 * @brief Waits for a rotate from MiReferenceRotatingRange to finish and drops the reference.
 *
 * @remarks No Mm lock may be held.
 */
VOID
NTAPI
MiWaitForRotatingRange(
    _In_ PVOID Rotate)
{
    PMI_ACTIVE_ROTATE ActiveRotate = Rotate;

    KeWaitForSingleObject(&ActiveRotate->Done, Executive, KernelMode, FALSE, NULL);
    MiDereferenceActiveRotate(ActiveRotate);
}

static
PMI_ACTIVE_ROTATE
MiStartRotate(
    _In_ PEPROCESS Process,
    _In_ PMMVAD Vad)
{
    PMI_ACTIVE_ROTATE Rotate;
    KIRQL OldIrql;

    Rotate = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Rotate), TAG_ROTATE);
    if (Rotate == NULL)
        return NULL;

    Rotate->Process = Process;
    Rotate->Thread = PsGetCurrentThread();
    Rotate->StartingVpn = Vad->StartingVpn;
    Rotate->EndingVpn = Vad->EndingVpn;
    Rotate->References = 1;
    KeInitializeEvent(&Rotate->Done, NotificationEvent, FALSE);

    KeAcquireSpinLock(&MiActiveRotateLock, &OldIrql);
    InsertTailList(&MiActiveRotateList, &Rotate->Links);
    InterlockedIncrement(&MiActiveRotateCount);
    KeReleaseSpinLock(&MiActiveRotateLock, OldIrql);

    return Rotate;
}

static
VOID
MiFinishRotate(
    _In_ PMI_ACTIVE_ROTATE Rotate)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&MiActiveRotateLock, &OldIrql);
    RemoveEntryList(&Rotate->Links);
    InterlockedDecrement(&MiActiveRotateCount);
    KeReleaseSpinLock(&MiActiveRotateLock, OldIrql);

    KeSetEvent(&Rotate->Done, IO_NO_INCREMENT, FALSE);
    MiDereferenceActiveRotate(Rotate);
}

/**
 * @brief Gets the caching a rotate view was created with.
 */
static
MEMORY_CACHING_TYPE
MiGetRotateViewCaching(
    _In_ PMMVAD Vad)
{
    ULONG Protection = (ULONG)Vad->u.VadFlags.Protection;

    if (((Protection & MM_PROTECT_SPECIAL) == MM_WRITECOMBINE) &&
        (Protection & MM_PROTECT_ACCESS))
    {
        return MmWriteCombined;
    }

    if ((Protection & MM_PROTECT_SPECIAL) == MM_NOCACHE)
        return MmNonCached;

    return MmCached;
}

/**
 * @brief Gets the caching a page of a rotate is mapped with. RAM keeps the caching it already has.
 */
static
MI_PFN_CACHE_ATTRIBUTE
MiGetRotatePageCaching(
    _In_ PFN_NUMBER PageFrameIndex,
    _In_ MEMORY_CACHING_TYPE CacheType)
{
    PMMPFN Pfn1 = MiGetPfnEntry(PageFrameIndex);

    if ((Pfn1 != NULL) && (Pfn1->u3.e1.CacheAttribute != MiNotMapped))
        return (MI_PFN_CACHE_ATTRIBUTE)Pfn1->u3.e1.CacheAttribute;

    return MiPlatformCacheAttributes[Pfn1 == NULL][CacheType];
}

static
VOID
MiSetRotatePteCaching(
    _Inout_ PMMPTE TempPte,
    _In_ MI_PFN_CACHE_ATTRIBUTE CacheAttribute)
{
    if (CacheAttribute == MiNonCached)
        MI_MAKE_PTE_NON_CACHED(TempPte);
    else if (CacheAttribute == MiWriteCombined)
        MI_MAKE_PTE_WRITE_COMBINE(TempPte);
}

static
PMDL
MiAllocateRotateMdl(
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    PMDL Mdl;

    Mdl = ExAllocatePoolWithTag(NonPagedPool, MmSizeOfMdl(Address, Size), TAG_ROTATE_MDL);
    if (Mdl != NULL)
        MmInitializeMdl(Mdl, Address, Size);

    return Mdl;
}

/**
 * @brief Removes a system mapping a copy routine left on an MDL of ours.
 */
static
VOID
MiUnmapRotateMdl(
    _In_ PMDL Mdl)
{
    if (Mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA)
        MmUnmapLockedPages(Mdl->MappedSystemVa, Mdl);
}

/**
 * @brief Copies pages with the processor, for when the caller's copy routine could not.
 */
static
VOID
MiCopyRotatePages(
    _In_ PMDL DestinationMdl,
    _In_ PMDL SourceMdl,
    _In_ PFN_COUNT PageCount,
    _In_ MEMORY_CACHING_TYPE CacheType)
{
    PPFN_NUMBER DestinationPages = MmGetMdlPfnArray(DestinationMdl);
    PPFN_NUMBER SourcePages = MmGetMdlPfnArray(SourceMdl);
    PMMPTE SystemPtes;
    MMPTE TempPte;

    while (PageCount != 0)
    {
        SystemPtes = MiReserveSystemPtes(2, SystemPteSpace);
        if (SystemPtes == NULL)
        {
            DPRINT1("No system PTEs to copy a rotated range\n");
            return;
        }

        TempPte = ValidKernelPte;
        TempPte.u.Hard.PageFrameNumber = *DestinationPages;
        MiSetRotatePteCaching(&TempPte, MiGetRotatePageCaching(*DestinationPages, CacheType));
        MI_WRITE_VALID_PTE(&SystemPtes[0], TempPte);

        TempPte = ValidKernelPte;
        TempPte.u.Hard.PageFrameNumber = *SourcePages;
        MiSetRotatePteCaching(&TempPte, MiGetRotatePageCaching(*SourcePages, CacheType));
        MI_WRITE_VALID_PTE(&SystemPtes[1], TempPte);

        RtlCopyMemory(MiPteToAddress(&SystemPtes[0]), MiPteToAddress(&SystemPtes[1]), PAGE_SIZE);

        MiReleaseSystemPtes(SystemPtes, 2, SystemPteSpace);

        DestinationPages++;
        SourcePages++;
        PageCount--;
    }
}

/**
 * @brief Tells whether a page of a rotate view is backed by a frame buffer right now.
 *
 * @remarks The working set lock of the current process must be held.
 */
static
BOOLEAN
MiIsRotatedToFrameBuffer(
    _In_ ULONG_PTR Address)
{
    PMMPTE PointerPte;
    MMPTE TempPte;

#if (_MI_PAGING_LEVELS == 4)
    if (MiAddressToPxe((PVOID)Address)->u.Hard.Valid == 0)
        return FALSE;
#endif
#if (_MI_PAGING_LEVELS >= 3)
    if (MiAddressToPpe((PVOID)Address)->u.Hard.Valid == 0)
        return FALSE;
#endif
    if (MiAddressToPde((PVOID)Address)->u.Hard.Valid == 0)
        return FALSE;

    PointerPte = MiAddressToPte((PVOID)Address);
    TempPte = *PointerPte;

    return (TempPte.u.Hard.Valid == 1) && MiIsPteMappingForeignPage(PointerPte, &TempPte);
}

/**
 * @brief Takes away the page behind a PTE of a rotate view and leaves a demand zero PTE,
 * which faults of other threads wait on until the rotate is done.
 *
 * @remarks The working set lock and the PFN lock must be held, the page table must exist.
 */
static
VOID
MiRotateClearPte(
    _In_ PMMPTE PointerPte,
    _In_ PVOID Address,
    _In_ PEPROCESS Process,
    _In_ ULONG Protection)
{
    MMPTE TempPte = *PointerPte;
    PMMPDE PointerPde;

    if (TempPte.u.Long == 0)
    {
        /* Committed but never touched, one more entry of the page table is used now */
        MiIncrementPageTableReferences(Address);
    }
    else if (TempPte.u.Hard.Valid == 1)
    {
        if (MiIsPteMappingForeignPage(PointerPte, &TempPte))
        {
            /* A frame buffer page, its owner keeps it */
            PointerPde = MiPteToPde(PointerPte);
            MI_ERASE_PTE(PointerPte);
            MiDecrementShareCount(MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber),
                                  PointerPde->u.Hard.PageFrameNumber);
        }
        else
        {
            MiDeletePte(PointerPte, Address, Process, NULL);
        }
    }
    else if ((TempPte.u.Soft.Transition == 1) || (TempPte.u.Soft.PageFileHigh != 0))
    {
        MiDeletePte(PointerPte, Address, Process, NULL);
    }

    MI_MAKE_SOFTWARE_PTE(&TempPte, Protection);
    MI_WRITE_INVALID_PTE(PointerPte, TempPte);
}

/**
 * @brief Makes a PTE of a rotate view map a frame buffer page.
 *
 * @remarks The working set lock and the PFN lock must be held.
 */
static
VOID
MiRotateMapFramePage(
    _In_ PMMPTE PointerPte,
    _In_ PFN_NUMBER PageFrameIndex,
    _In_ ULONG Protection,
    _In_ MEMORY_CACHING_TYPE CacheType)
{
    PMMPDE PointerPde = MiPteToPde(PointerPte);
    MMPTE TempPte;

    MI_MAKE_HARDWARE_PTE_USER(&TempPte, PointerPte, Protection & MM_PROTECT_ACCESS, PageFrameIndex);
    MiSetRotatePteCaching(&TempPte, MiGetRotatePageCaching(PageFrameIndex, CacheType));
    MI_WRITE_VALID_PTE(PointerPte, TempPte);

    /* The page is not ours, only the page table counts one more valid entry */
    MI_PFN_ELEMENT(PointerPde->u.Hard.PageFrameNumber)->u2.ShareCount++;
}

/**
 * @brief Takes a free page and holds it the way pages of an MDL are held,
 * so it can be given back if the rotate cannot finish.
 *
 * @remarks The PFN lock must be held and a page must be available.
 */
static
PFN_NUMBER
MiHoldRotatePage(
    _In_ PEPROCESS Process)
{
    PFN_NUMBER PageFrameIndex;
    PMMPFN Pfn1;

    PageFrameIndex = MiRemoveAnyPage(MI_GET_NEXT_PROCESS_COLOR(Process));
    ASSERT(PageFrameIndex != 0);

    Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
    ASSERT(Pfn1->u3.e2.ReferenceCount == 0);
    Pfn1->u3.e2.ReferenceCount = 1;
    Pfn1->u2.ShareCount = 1;
    Pfn1->u3.e1.PageLocation = ActiveAndValid;
    MI_SET_PFN_DELETED(Pfn1);

    return PageFrameIndex;
}

/**
 * @brief Gives back a page from MiHoldRotatePage.
 *
 * @remarks The PFN lock must be held.
 */
static
VOID
MiReleaseRotatePage(
    _In_ PFN_NUMBER PageFrameIndex)
{
    PMMPFN Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);

    Pfn1->u3.e1.PageLocation = StandbyPageList;
    Pfn1->u2.ShareCount = 0;
    MiDecrementReferenceCount(Pfn1, PageFrameIndex);
}

/**
 * @brief Makes a page from MiHoldRotatePage a private page of the process behind a PTE.
 *
 * @remarks The working set lock and the PFN lock must be held, the PTE must hold the
 * demand zero PTE MiRotateClearPte left.
 */
static
VOID
MiRotateMapPrivatePage(
    _In_ PMMPTE PointerPte,
    _In_ PFN_NUMBER PageFrameIndex,
    _In_ ULONG Protection)
{
    PMMPFN Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
    MMPTE TempPte;

    Pfn1->u2.ShareCount = 0;
    Pfn1->u3.e2.ReferenceCount = 0;
    MiInitializePfn(PageFrameIndex, PointerPte, TRUE);

    MI_MAKE_HARDWARE_PTE_USER(&TempPte, PointerPte, Protection, PageFrameIndex);
    if (MI_IS_PAGE_WRITEABLE(&TempPte))
        MI_MAKE_DIRTY_PAGE(&TempPte);
    MI_WRITE_VALID_PTE(PointerPte, TempPte);
}

/**
 * @brief Moves a range of a rotate view onto the frame buffer pages of an MDL.
 */
static
NTSTATUS
MiRotateToFrameBuffer(
    _In_ ULONG_PTR StartAddress,
    _In_ SIZE_T Size,
    _In_opt_ PMDL NewMdl,
    _In_ BOOLEAN CopyContents,
    _In_opt_ PMM_ROTATE_COPY_CALLBACK_FUNCTION CopyFunction,
    _In_opt_ PVOID Context,
    _In_ ULONG Protection,
    _In_ MEMORY_CACHING_TYPE CacheType)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR Address, LastAddress = StartAddress + Size - 1;
    ULONG DemandZeroProtection = MM_READWRITE | (Protection & MM_PROTECT_SPECIAL);
    PFN_COUNT PageCount;
    PPFN_NUMBER NewPages;
    PMMPTE PointerPte;
    PMDL OldMdl;
    KIRQL OldIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Size > MAXULONG)
        return STATUS_INVALID_BUFFER_SIZE;

    PageCount = (PFN_COUNT)(Size >> PAGE_SHIFT);
    if ((NewMdl == NULL) ||
        (ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(NewMdl), MmGetMdlByteCount(NewMdl)) < PageCount))
    {
        return STATUS_INVALID_PARAMETER_3;
    }

    OldMdl = MiAllocateRotateMdl((PVOID)StartAddress, Size);
    if (OldMdl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* The pages there are now stay around until their contents are copied */
    _SEH2_TRY
    {
        MmProbeAndLockPages(OldMdl, UserMode, IoReadAccess);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(OldMdl, TAG_ROTATE_MDL);
        return Status;
    }

    MmLockAddressSpace(&Process->Vm);
    if (Process->VmDeleted)
    {
        MmUnlockAddressSpace(&Process->Vm);
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto Cleanup;
    }

    MiLockProcessWorkingSetUnsafe(Process, Thread);

    for (Address = StartAddress; Address <= LastAddress; Address += PAGE_SIZE)
    {
        PointerPte = MiAddressToPte((PVOID)Address);
        if ((Address == StartAddress) || MiIsPteOnPdeBoundary(PointerPte))
            MiMakePdeExistAndMakeValid(MiAddressToPde((PVOID)Address), Process, MM_NOIRQL);

        OldIrql = MiAcquirePfnLock();
        MiRotateClearPte(PointerPte, (PVOID)Address, Process, DemandZeroProtection);
        MiReleasePfnLock(OldIrql);
    }

    KeFlushProcessTb();
    MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    MmUnlockAddressSpace(&Process->Vm);

    if (CopyContents)
    {
        OldMdl->MdlFlags |= MDL_MAPPING_CAN_FAIL;
        if ((CopyFunction == NULL) || !NT_SUCCESS(CopyFunction(NewMdl, OldMdl, Context)))
            MiCopyRotatePages(NewMdl, OldMdl, PageCount, CacheType);
    }

    MmLockAddressSpace(&Process->Vm);
    if (Process->VmDeleted)
    {
        /* The address space went away while copying, nothing is left to map */
        Status = STATUS_PROCESS_IS_TERMINATING;
    }
    else
    {
        MiLockProcessWorkingSetUnsafe(Process, Thread);

        NewPages = MmGetMdlPfnArray(NewMdl);
        for (Address = StartAddress; Address <= LastAddress; Address += PAGE_SIZE)
        {
            OldIrql = MiAcquirePfnLock();
            MiRotateMapFramePage(MiAddressToPte((PVOID)Address), *NewPages++, Protection, CacheType);
            MiReleasePfnLock(OldIrql);
        }

        MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    }
    MmUnlockAddressSpace(&Process->Vm);

Cleanup:
    MmUnlockPages(OldMdl);
    ExFreePoolWithTag(OldMdl, TAG_ROTATE_MDL);
    return Status;
}

/**
 * @brief Moves the frame buffer pages of a range of a rotate view back to fresh
 * private pages, copying their contents. Pages that are regular memory stay.
 *
 * @param[out] Done
 * Bytes from the start of the range that are regular memory now.
 */
static
NTSTATUS
MiRotateToRegularMemory(
    _In_ ULONG_PTR StartAddress,
    _In_ SIZE_T Size,
    _In_opt_ PMM_ROTATE_COPY_CALLBACK_FUNCTION CopyFunction,
    _In_opt_ PVOID Context,
    _In_ ULONG Protection,
    _In_ MEMORY_CACHING_TYPE CacheType,
    _Out_ PSIZE_T Done)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR Address = StartAddress, RunStart, LastAddress = StartAddress + Size - 1;
    ULONG DemandZeroProtection = MM_READWRITE | (Protection & MM_PROTECT_SPECIAL);
    SIZE_T MdlSize = (Size > (MAXULONG & ~(PAGE_SIZE - 1))) ? (MAXULONG & ~(PAGE_SIZE - 1)) : Size;
    PFN_COUNT RunPages, Index, MaxRunPages = (PFN_COUNT)(MdlSize >> PAGE_SHIFT);
    PPFN_NUMBER SourcePages, DestinationPages;
    PMDL SourceMdl, DestinationMdl;
    PMMPTE PointerPte;
    KIRQL OldIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    *Done = 0;

    SourceMdl = MiAllocateRotateMdl((PVOID)StartAddress, MdlSize);
    DestinationMdl = MiAllocateRotateMdl((PVOID)StartAddress, MdlSize);
    if ((SourceMdl == NULL) || (DestinationMdl == NULL))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    while (Address <= LastAddress)
    {
        MmLockAddressSpace(&Process->Vm);
        if (Process->VmDeleted)
        {
            MmUnlockAddressSpace(&Process->Vm);
            Status = STATUS_PROCESS_IS_TERMINATING;
            break;
        }

        MiLockProcessWorkingSetUnsafe(Process, Thread);

        while ((Address <= LastAddress) && !MiIsRotatedToFrameBuffer(Address))
            Address += PAGE_SIZE;

        RunStart = Address;
        RunPages = 0;
        while ((Address <= LastAddress) && (RunPages < MaxRunPages) && MiIsRotatedToFrameBuffer(Address))
        {
            Address += PAGE_SIZE;
            RunPages++;
        }

        if (RunPages == 0)
        {
            MiUnlockProcessWorkingSetUnsafe(Process, Thread);
            MmUnlockAddressSpace(&Process->Vm);
            *Done = Size;
            break;
        }

        OldIrql = MiAcquirePfnLock();

        /* Without the pages, the caller comes back for the rest later */
        if (MmAvailablePages < RunPages)
        {
            MiReleasePfnLock(OldIrql);
            MiUnlockProcessWorkingSetUnsafe(Process, Thread);
            MmUnlockAddressSpace(&Process->Vm);
            *Done = RunStart - StartAddress;
            Status = STATUS_WAS_LOCKED;
            break;
        }

        MmInitializeMdl(SourceMdl, (PVOID)RunStart, (SIZE_T)RunPages << PAGE_SHIFT);
        MmInitializeMdl(DestinationMdl, (PVOID)RunStart, (SIZE_T)RunPages << PAGE_SHIFT);
        SourceMdl->MdlFlags |= MDL_PAGES_LOCKED | MDL_MAPPING_CAN_FAIL;
        DestinationMdl->MdlFlags |= MDL_PAGES_LOCKED | MDL_MAPPING_CAN_FAIL;
        SourcePages = MmGetMdlPfnArray(SourceMdl);
        DestinationPages = MmGetMdlPfnArray(DestinationMdl);

        for (Index = 0; Index < RunPages; Index++)
        {
            PointerPte = MiAddressToPte((PVOID)(RunStart + ((ULONG_PTR)Index << PAGE_SHIFT)));

            SourcePages[Index] = PFN_FROM_PTE(PointerPte);
            if (MiGetPfnEntry(SourcePages[Index]) == NULL)
                SourceMdl->MdlFlags |= MDL_IO_SPACE;

            MiRotateClearPte(PointerPte,
                             (PVOID)(RunStart + ((ULONG_PTR)Index << PAGE_SHIFT)),
                             Process,
                             DemandZeroProtection);
            DestinationPages[Index] = MiHoldRotatePage(Process);
        }

        MiReleasePfnLock(OldIrql);
        KeFlushProcessTb();
        MiUnlockProcessWorkingSetUnsafe(Process, Thread);
        MmUnlockAddressSpace(&Process->Vm);

        /* The fresh pages can still have cache lines from their last use */
        if (CacheType != MmCached)
            KeInvalidateAllCaches();

        if ((CopyFunction == NULL) || !NT_SUCCESS(CopyFunction(DestinationMdl, SourceMdl, Context)))
            MiCopyRotatePages(DestinationMdl, SourceMdl, RunPages, CacheType);

        MiUnmapRotateMdl(SourceMdl);
        MiUnmapRotateMdl(DestinationMdl);

        MmLockAddressSpace(&Process->Vm);
        if (Process->VmDeleted)
        {
            /* The address space went away while copying, give the pages back */
            OldIrql = MiAcquirePfnLock();
            for (Index = 0; Index < RunPages; Index++)
                MiReleaseRotatePage(DestinationPages[Index]);
            MiReleasePfnLock(OldIrql);

            MmUnlockAddressSpace(&Process->Vm);
            *Done = RunStart - StartAddress;
            Status = STATUS_PROCESS_IS_TERMINATING;
            break;
        }

        MiLockProcessWorkingSetUnsafe(Process, Thread);

        for (Index = 0; Index < RunPages; Index++)
        {
            PVOID PageAddress = (PVOID)(RunStart + ((ULONG_PTR)Index << PAGE_SHIFT));

            OldIrql = MiAcquirePfnLock();
            MiRotateMapPrivatePage(MiAddressToPte(PageAddress), DestinationPages[Index], Protection);
            MiReleasePfnLock(OldIrql);

            MiAddValidPageToWorkingSet(PageAddress, 0);
        }

        MiUnlockProcessWorkingSetUnsafe(Process, Thread);
        MmUnlockAddressSpace(&Process->Vm);

        *Done = Address - StartAddress;
    }

Cleanup:
    if (SourceMdl != NULL)
        ExFreePoolWithTag(SourceMdl, TAG_ROTATE_MDL);
    if (DestinationMdl != NULL)
        ExFreePoolWithTag(DestinationMdl, TAG_ROTATE_MDL);
    return Status;
}

/**
 * @brief Drops the frame buffer pages of a range of a rotate view, leaving demand zero memory.
 * Pages that are regular memory stay.
 */
static
NTSTATUS
MiRotateToDemandZero(
    _In_ ULONG_PTR StartAddress,
    _In_ SIZE_T Size,
    _In_ ULONG Protection)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR Address, LastAddress = StartAddress + Size - 1;
    ULONG DemandZeroProtection = MM_READWRITE | (Protection & MM_PROTECT_SPECIAL);
    KIRQL OldIrql;

    MmLockAddressSpace(&Process->Vm);
    if (Process->VmDeleted)
    {
        MmUnlockAddressSpace(&Process->Vm);
        return STATUS_PROCESS_IS_TERMINATING;
    }

    MiLockProcessWorkingSetUnsafe(Process, Thread);

    for (Address = StartAddress; Address <= LastAddress; Address += PAGE_SIZE)
    {
        if (!MiIsRotatedToFrameBuffer(Address))
            continue;

        OldIrql = MiAcquirePfnLock();
        MiRotateClearPte(MiAddressToPte((PVOID)Address), (PVOID)Address, Process, DemandZeroProtection);
        MiReleasePfnLock(OldIrql);
    }

    KeFlushProcessTb();
    MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    MmUnlockAddressSpace(&Process->Vm);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Moves the pages behind a MEM_ROTATE view of the current process between
 * regular memory and a frame buffer.
 *
 * @param[in] VirtualAddress
 * The page aligned start of the range to rotate.
 *
 * @param[in,out] NumberOfBytes
 * On input, the page aligned size of the range. On output, the number of
 * bytes that were rotated.
 *
 * @param[in] NewMdl
 * The frame buffer pages, used when rotating toward the frame buffer.
 *
 * @param[in] Direction
 * Which way to rotate, and whether the contents are copied.
 *
 * @param[in] CopyFunction
 * The routine that copies the contents between the two sets of pages.
 *
 * @param[in] Context
 * Passed through to @p CopyFunction.
 *
 * @return
 * STATUS_SUCCESS, STATUS_WAS_LOCKED when only part of the range could be
 * moved back to regular memory for now, STATUS_CONFLICTING_ADDRESSES if the
 * range is not inside a rotate view, STATUS_ACCESS_VIOLATION if nothing is
 * mapped there, or a parameter error.
 */
NTSTATUS
NTAPI
MmRotatePhysicalView(
    _In_ PVOID VirtualAddress,
    _Inout_ PSIZE_T NumberOfBytes,
    _In_opt_ PMDLX NewMdl,
    _In_ MM_ROTATE_DIRECTION Direction,
    _In_ PMM_ROTATE_COPY_CALLBACK_FUNCTION CopyFunction,
    _In_opt_ PVOID Context)
{
    PEPROCESS Process = PsGetCurrentProcess();
    ULONG_PTR StartAddress = (ULONG_PTR)VirtualAddress;
    ULONG_PTR LastAddress;
    SIZE_T Size = *NumberOfBytes;
    SIZE_T Done = 0;
    PMI_ACTIVE_ROTATE Rotate;
    PVOID OtherRotate;
    MEMORY_CACHING_TYPE CacheType;
    ULONG Protection;
    PMMVAD Vad;
    NTSTATUS Status;

    PAGED_CODE();

    if (BYTE_OFFSET(StartAddress))
    {
        Status = STATUS_INVALID_PARAMETER_1;
        goto Quit;
    }

    LastAddress = StartAddress + Size - 1;
    if (BYTE_OFFSET(Size) || (LastAddress <= StartAddress))
    {
        Status = STATUS_INVALID_PARAMETER_2;
        goto Quit;
    }

    if (Direction >= MmMaximumRotateDirection)
    {
        Status = STATUS_INVALID_PARAMETER_3;
        goto Quit;
    }

Retry:
    MmLockAddressSpace(&Process->Vm);

    if (Process->VmDeleted)
    {
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto QuitUnlock;
    }

    Vad = MiLocateAddress(VirtualAddress);
    if (Vad == NULL)
    {
        Status = STATUS_ACCESS_VIOLATION;
        goto QuitUnlock;
    }

    if ((Vad->u.VadFlags.VadType != VadRotatePhysical) ||
        (Vad->EndingVpn < (LastAddress >> PAGE_SHIFT)))
    {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto QuitUnlock;
    }

    /* One rotate at a time in a view */
    OtherRotate = MiReferenceRotatingRange(Process, VirtualAddress);
    if (OtherRotate != NULL)
    {
        MmUnlockAddressSpace(&Process->Vm);
        MiWaitForRotatingRange(OtherRotate);
        goto Retry;
    }

    Rotate = MiStartRotate(Process, Vad);
    if (Rotate == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto QuitUnlock;
    }

    Protection = (ULONG)Vad->u.VadFlags.Protection;
    CacheType = MiGetRotateViewCaching(Vad);
    MmUnlockAddressSpace(&Process->Vm);

    if (Direction <= MmToFrameBufferNoCopy)
    {
        Status = MiRotateToFrameBuffer(StartAddress,
                                       Size,
                                       NewMdl,
                                       (BOOLEAN)(Direction == MmToFrameBuffer),
                                       CopyFunction,
                                       Context,
                                       Protection,
                                       CacheType);
        if (NT_SUCCESS(Status))
            Done = Size;
    }
    else if (Direction == MmToRegularMemory)
    {
        Status = MiRotateToRegularMemory(StartAddress,
                                         Size,
                                         CopyFunction,
                                         Context,
                                         Protection,
                                         CacheType,
                                         &Done);
    }
    else
    {
        Status = MiRotateToDemandZero(StartAddress, Size, Protection);
        if (NT_SUCCESS(Status))
            Done = Size;
    }

    MiFinishRotate(Rotate);
    *NumberOfBytes = Done;
    return Status;

QuitUnlock:
    MmUnlockAddressSpace(&Process->Vm);
Quit:
    *NumberOfBytes = 0;
    return Status;
}

/**
 * @brief
 * Checks that every range lies in user space, is not empty and does not wrap.
 */
static
BOOLEAN
MiAreMemoryRangesValid(
    _In_reads_(Count) PMEMORY_RANGE_ENTRY Ranges,
    _In_ ULONG_PTR Count)
{
    ULONG_PTR Index;
    ULONG_PTR Start, Last;
    ULONG_PTR Pages, TotalPages = 0;

    for (Index = 0; Index < Count; Index++)
    {
        Start = (ULONG_PTR)Ranges[Index].VirtualAddress;
        if ((Start > (ULONG_PTR)MmHighestUserAddress) || (Ranges[Index].NumberOfBytes == 0))
            return FALSE;

        Last = Start + Ranges[Index].NumberOfBytes - 1;
        if ((Last < Start) || (Last > (ULONG_PTR)MmHighestUserAddress))
            return FALSE;

        Pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(Start, Ranges[Index].NumberOfBytes);
        if (TotalPages + Pages < TotalPages)
            return FALSE;

        TotalPages += Pages;
    }

    return TRUE;
}

/* Ranges captured on the stack before pool is needed */
#define MI_LOCAL_RANGE_COUNT    16

/**
 * @brief
 * Applies a memory manager hint to a set of ranges in a process.
 *
 * @param[in] ProcessHandle
 * The process that owns the ranges. It needs PROCESS_VM_OPERATION access.
 *
 * @param[in] VmInformationClass
 * The kind of hint. Every class but VmCfgCallTargetInformation takes a ULONG.
 *
 * @param[in] NumberOfEntries
 * The number of entries in @p VirtualAddresses.
 *
 * @param[in] VirtualAddresses
 * The user mode ranges the hint applies to.
 *
 * @param[in] VmInformation
 * The class specific input.
 *
 * @param[in] VmInformationLength
 * The size of @p VmInformation, in bytes.
 *
 * @return
 * STATUS_SUCCESS if the hint was accepted, STATUS_NOT_SUPPORTED for control
 * flow guard, dirty state tracking, hot patching and physical contiguity, or a
 * parameter error.
 *
 * @remarks
 * Prefetching, page priorities, prepopulating and trimming are accepted
 * without acting on the pages, they fault in and out as usual.
 */
NTSTATUS
NTAPI
NtSetInformationVirtualMemory(
    _In_ HANDLE ProcessHandle,
    _In_ VIRTUAL_MEMORY_INFORMATION_CLASS VmInformationClass,
    _In_ ULONG_PTR NumberOfEntries,
    _In_reads_(NumberOfEntries) PMEMORY_RANGE_ENTRY VirtualAddresses,
    _In_reads_bytes_(VmInformationLength) PVOID VmInformation,
    _In_ ULONG VmInformationLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    MEMORY_RANGE_ENTRY LocalRanges[MI_LOCAL_RANGE_COUNT];
    PMEMORY_RANGE_ENTRY Ranges = LocalRanges;
    PEPROCESS Process;
    ULONG Value = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if ((ULONG)VmInformationClass >= MaxVmInfoClass)
        return STATUS_INVALID_PARAMETER_2;

    if (VmInformationClass == VmCfgCallTargetInformation)
    {
        if (VmInformationLength != sizeof(CFG_CALL_TARGET_LIST_INFORMATION))
            return STATUS_INVALID_PARAMETER_6;
    }
    else
    {
        if (VmInformation == NULL)
            return STATUS_INVALID_PARAMETER_5;

        if (VmInformationLength != sizeof(ULONG))
            return STATUS_INVALID_PARAMETER_6;

        if (VmInformationClass == VmImageHotPatchInformation)
            return STATUS_NOT_SUPPORTED;
    }

    if ((NumberOfEntries == 0) ||
        (NumberOfEntries > (MAXULONG_PTR / sizeof(MEMORY_RANGE_ENTRY))))
    {
        return STATUS_INVALID_PARAMETER_3;
    }

    if (VmInformationClass != VmCfgCallTargetInformation)
    {
        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(VmInformation, sizeof(ULONG), sizeof(ULONG));
            Value = *(PULONG)VmInformation;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    if (ProcessHandle == NtCurrentProcess())
    {
        Process = PsGetCurrentProcess();
    }
    else
    {
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_OPERATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (NumberOfEntries > MI_LOCAL_RANGE_COUNT)
    {
        Ranges = ExAllocatePoolWithTag(PagedPool, NumberOfEntries * sizeof(*Ranges), TAG_MM);
        if (Ranges == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }
    }

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(VirtualAddresses, NumberOfEntries * sizeof(*Ranges), sizeof(ULONG));
        RtlCopyMemory(Ranges, VirtualAddresses, NumberOfEntries * sizeof(*Ranges));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Dirty state tracking only works on the calling process */
    if ((VmInformationClass == VmPageDirtyStateInformation) && (Process != PsGetCurrentProcess()))
    {
        Status = STATUS_INVALID_PARAMETER_1;
        goto Quit;
    }

    if (!MiAreMemoryRangesValid(Ranges, NumberOfEntries))
    {
        Status = STATUS_INVALID_PARAMETER_4;
        goto Quit;
    }

    switch (VmInformationClass)
    {
        case VmPrefetchInformation:
        case VmRemoveFromWorkingSetInformation:
            /* Only the low priority flag is defined */
            if (Value & ~1UL)
                Status = STATUS_INVALID_PARAMETER_5;
            break;

        case VmPagePriorityInformation:
            if (Value > MI_MAXIMUM_PAGE_PRIORITY)
                Status = STATUS_INVALID_PARAMETER_5;
            break;

        case VmCfgCallTargetInformation:
            Status = (NumberOfEntries == 1) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER_4;
            break;

        case VmPageDirtyStateInformation:
            Status = (Value == 0) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER_5;
            break;

        case VmPhysicalContiguityInformation:
            /* Only the large page sizes can be asked for */
#ifdef _WIN64
            if ((Value != 2 * _1MB) && (Value != _1GB))
#else
            if (Value != 2 * _1MB)
#endif
            {
                Status = STATUS_NOT_SUPPORTED;
            }
            else if (!SeSinglePrivilegeCheck(SeLockMemoryPrivilege, PreviousMode))
            {
                Status = STATUS_PRIVILEGE_NOT_HELD;
            }
            else
            {
                Status = STATUS_NOT_SUPPORTED;
            }
            break;

        case VmVirtualMachinePrepopulateInformation:
            if (Value != 0)
                Status = STATUS_INVALID_PARAMETER;
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

Quit:
    if (Ranges != LocalRanges && Ranges != NULL)
        ExFreePoolWithTag(Ranges, TAG_MM);

    if (ProcessHandle != NtCurrentProcess())
        ObDereferenceObject(Process);

    return Status;
}

/* SYSTEM CALLS ***************************************************************/

NTSTATUS
NTAPI
NtReadVirtualMemory(IN HANDLE ProcessHandle,
                    IN PVOID BaseAddress,
                    OUT PVOID Buffer,
                    IN SIZE_T NumberOfBytesToRead,
                    OUT PSIZE_T NumberOfBytesRead OPTIONAL)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PEPROCESS Process;
    NTSTATUS Status = STATUS_SUCCESS;
    SIZE_T BytesRead = 0;
    PAGED_CODE();

    //
    // Check if we came from user mode
    //
    if (PreviousMode != KernelMode)
    {
        //
        // Validate the read addresses
        //
        if ((((ULONG_PTR)BaseAddress + NumberOfBytesToRead) < (ULONG_PTR)BaseAddress) ||
            (((ULONG_PTR)Buffer + NumberOfBytesToRead) < (ULONG_PTR)Buffer) ||
            (((ULONG_PTR)BaseAddress + NumberOfBytesToRead) > MmUserProbeAddress) ||
            (((ULONG_PTR)Buffer + NumberOfBytesToRead) > MmUserProbeAddress))
        {
            //
            // Don't allow to write into kernel space
            //
            return STATUS_ACCESS_VIOLATION;
        }

        //
        // Enter SEH for probe
        //
        _SEH2_TRY
        {
            //
            // Probe the output value
            //
            if (NumberOfBytesRead) ProbeForWriteSize_t(NumberOfBytesRead);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            //
            // Get exception code
            //
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    //
    // Don't do zero-byte transfers
    //
    if (NumberOfBytesToRead)
    {
        //
        // Reference the process
        //
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_READ,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)(&Process),
                                           NULL);
        if (NT_SUCCESS(Status))
        {
            //
            // Do the copy
            //
            Status = MmCopyVirtualMemory(Process,
                                         BaseAddress,
                                         PsGetCurrentProcess(),
                                         Buffer,
                                         NumberOfBytesToRead,
                                         PreviousMode,
                                         &BytesRead);

            //
            // Dereference the process
            //
            ObDereferenceObject(Process);
        }
    }

    //
    // Check if the caller sent this parameter
    //
    if (NumberOfBytesRead)
    {
        //
        // Enter SEH to guard write
        //
        _SEH2_TRY
        {
            //
            // Return the number of bytes read
            //
            *NumberOfBytesRead = BytesRead;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
        }
        _SEH2_END;
    }

    //
    // Return status
    //
    return Status;
}

NTSTATUS
NTAPI
NtWriteVirtualMemory(IN HANDLE ProcessHandle,
                     IN PVOID BaseAddress,
                     IN PVOID Buffer,
                     IN SIZE_T NumberOfBytesToWrite,
                     OUT PSIZE_T NumberOfBytesWritten OPTIONAL)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PEPROCESS Process;
    NTSTATUS Status = STATUS_SUCCESS;
    SIZE_T BytesWritten = 0;
    PAGED_CODE();

    //
    // Check if we came from user mode
    //
    if (PreviousMode != KernelMode)
    {
        //
        // Validate the read addresses
        //
        if ((((ULONG_PTR)BaseAddress + NumberOfBytesToWrite) < (ULONG_PTR)BaseAddress) ||
            (((ULONG_PTR)Buffer + NumberOfBytesToWrite) < (ULONG_PTR)Buffer) ||
            (((ULONG_PTR)BaseAddress + NumberOfBytesToWrite) > MmUserProbeAddress) ||
            (((ULONG_PTR)Buffer + NumberOfBytesToWrite) > MmUserProbeAddress))
        {
            //
            // Don't allow to write into kernel space
            //
            return STATUS_ACCESS_VIOLATION;
        }

        //
        // Enter SEH for probe
        //
        _SEH2_TRY
        {
            //
            // Probe the output value
            //
            if (NumberOfBytesWritten) ProbeForWriteSize_t(NumberOfBytesWritten);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            //
            // Get exception code
            //
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    //
    // Don't do zero-byte transfers
    //
    if (NumberOfBytesToWrite)
    {
        //
        // Reference the process
        //
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_WRITE,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Process,
                                           NULL);
        if (NT_SUCCESS(Status))
        {
            //
            // Do the copy
            //
            Status = MmCopyVirtualMemory(PsGetCurrentProcess(),
                                         Buffer,
                                         Process,
                                         BaseAddress,
                                         NumberOfBytesToWrite,
                                         PreviousMode,
                                         &BytesWritten);

            //
            // Dereference the process
            //
            ObDereferenceObject(Process);
        }
    }

    //
    // Check if the caller sent this parameter
    //
    if (NumberOfBytesWritten)
    {
        //
        // Enter SEH to guard write
        //
        _SEH2_TRY
        {
            //
            // Return the number of bytes written
            //
            *NumberOfBytesWritten = BytesWritten;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
        }
        _SEH2_END;
    }

    //
    // Return status
    //
    return Status;
}

NTSTATUS
NTAPI
NtFlushInstructionCache(_In_ HANDLE ProcessHandle,
                        _In_opt_ PVOID BaseAddress,
                        _In_ SIZE_T FlushSize)
{
    KAPC_STATE ApcState;
    PKPROCESS Process;
    NTSTATUS Status;
    PAGED_CODE();

    /* Is a base address given? */
    if (BaseAddress != NULL)
    {
        /* If the requested size is 0, there is nothing to do */
        if (FlushSize == 0)
        {
            return STATUS_SUCCESS;
        }

        /* Is this a user mode call? */
        if (ExGetPreviousMode() != KernelMode)
        {
            /* Make sure the base address is in user space */
            if (BaseAddress > MmHighestUserAddress)
            {
                DPRINT1("Invalid BaseAddress 0x%p\n", BaseAddress);
                return STATUS_ACCESS_VIOLATION;
            }
        }
    }

    /* Is another process requested? */
    if (ProcessHandle != NtCurrentProcess())
    {
        /* Reference the process */
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_WRITE,
                                           PsProcessType,
                                           ExGetPreviousMode(),
                                           (PVOID*)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to reference the process %p\n", ProcessHandle);
            return Status;
        }

        /* Attach to the process */
        KeStackAttachProcess(Process, &ApcState);
    }

    /* Forward to Ke */
    KeSweepICache(BaseAddress, FlushSize);

    /* Check if we attached */
    if (ProcessHandle != NtCurrentProcess())
    {
        /* Detach from the process and dereference it */
        KeUnstackDetachProcess(&ApcState);
        ObDereferenceObject(Process);
    }

    /* All done, return to caller */
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtProtectVirtualMemory(IN HANDLE ProcessHandle,
                       IN OUT PVOID *UnsafeBaseAddress,
                       IN OUT SIZE_T *UnsafeNumberOfBytesToProtect,
                       IN ULONG NewAccessProtection,
                       OUT PULONG UnsafeOldAccessProtection)
{
    PEPROCESS Process;
    ULONG OldAccessProtection;
    ULONG Protection;
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    PVOID BaseAddress = NULL;
    SIZE_T NumberOfBytesToProtect = 0;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    PAGED_CODE();

    //
    // Check for valid protection flags
    //
    Protection = NewAccessProtection & ~(PAGE_GUARD|PAGE_NOCACHE);
    if (Protection != PAGE_NOACCESS &&
        Protection != PAGE_READONLY &&
        Protection != PAGE_READWRITE &&
        Protection != PAGE_WRITECOPY &&
        Protection != PAGE_EXECUTE &&
        Protection != PAGE_EXECUTE_READ &&
        Protection != PAGE_EXECUTE_READWRITE &&
        Protection != PAGE_EXECUTE_WRITECOPY)
    {
        //
        // Fail
        //
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    //
    // Check if we came from user mode
    //
    if (PreviousMode != KernelMode)
    {
        //
        // Enter SEH for probing
        //
        _SEH2_TRY
        {
            //
            // Validate all outputs
            //
            ProbeForWritePointer(UnsafeBaseAddress);
            ProbeForWriteSize_t(UnsafeNumberOfBytesToProtect);
            ProbeForWriteUlong(UnsafeOldAccessProtection);

            //
            // Capture them
            //
            BaseAddress = *UnsafeBaseAddress;
            NumberOfBytesToProtect = *UnsafeNumberOfBytesToProtect;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            //
            // Get exception code
            //
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        //
        // Capture directly
        //
        BaseAddress = *UnsafeBaseAddress;
        NumberOfBytesToProtect = *UnsafeNumberOfBytesToProtect;
    }

    //
    // Catch illegal base address
    //
    if (BaseAddress > MM_HIGHEST_USER_ADDRESS) return STATUS_INVALID_PARAMETER_2;

    //
    // Catch illegal region size
    //
    if ((MmUserProbeAddress - (ULONG_PTR)BaseAddress) < NumberOfBytesToProtect)
    {
        //
        // Fail
        //
        return STATUS_INVALID_PARAMETER_3;
    }

    //
    // 0 is also illegal
    //
    if (!NumberOfBytesToProtect) return STATUS_INVALID_PARAMETER_3;

    //
    // Get a reference to the process
    //
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_VM_OPERATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)(&Process),
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    //
    // Check if we should attach
    //
    if (CurrentProcess != Process)
    {
        //
        // Do it
        //
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    //
    // Do the actual work
    //
    Status = MiProtectVirtualMemory(Process,
                                    &BaseAddress,
                                    &NumberOfBytesToProtect,
                                    NewAccessProtection,
                                    &OldAccessProtection);

    //
    // Detach if needed
    //
    if (Attached) KeUnstackDetachProcess(&ApcState);

    //
    // Release reference
    //
    ObDereferenceObject(Process);

    //
    // Enter SEH to return data
    //
    _SEH2_TRY
    {
        //
        // Return data to user
        //
        *UnsafeOldAccessProtection = OldAccessProtection;
        *UnsafeBaseAddress = BaseAddress;
        *UnsafeNumberOfBytesToProtect = NumberOfBytesToProtect;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    _SEH2_END;

    //
    // Return status
    //
    return Status;
}

FORCEINLINE
BOOLEAN
MI_IS_LOCKED_VA(
    PMMPFN Pfn1,
    ULONG LockType)
{
    // HACK until we have proper WSLIST support
    PMMWSLE Wsle = &Pfn1->Wsle;

    if ((LockType & MAP_PROCESS) && (Wsle->u1.e1.LockedInWs))
        return TRUE;
    if ((LockType & MAP_SYSTEM) && (Wsle->u1.e1.LockedInMemory))
        return TRUE;

    return FALSE;
}

FORCEINLINE
VOID
MI_LOCK_VA(
    PMMPFN Pfn1,
    ULONG LockType)
{
    // HACK until we have proper WSLIST support
    PMMWSLE Wsle = &Pfn1->Wsle;

    if (!Wsle->u1.e1.LockedInWs &&
        !Wsle->u1.e1.LockedInMemory)
    {
        MiReferenceProbedPageAndBumpLockCount(Pfn1);
    }

    if (LockType & MAP_PROCESS)
        Wsle->u1.e1.LockedInWs = 1;
    if (LockType & MAP_SYSTEM)
        Wsle->u1.e1.LockedInMemory = 1;
}

FORCEINLINE
VOID
MI_UNLOCK_VA(
    PMMPFN Pfn1,
    ULONG LockType)
{
    // HACK until we have proper WSLIST support
    PMMWSLE Wsle = &Pfn1->Wsle;

    if (LockType & MAP_PROCESS)
        Wsle->u1.e1.LockedInWs = 0;
    if (LockType & MAP_SYSTEM)
        Wsle->u1.e1.LockedInMemory = 0;

    if (!Wsle->u1.e1.LockedInWs &&
        !Wsle->u1.e1.LockedInMemory)
    {
        MiDereferencePfnAndDropLockCount(Pfn1);
    }
}

static
NTSTATUS
MiCheckVadsForLockOperation(
    _Inout_ PVOID *BaseAddress,
    _Inout_ PSIZE_T RegionSize,
    _Inout_ PVOID *EndAddress)

{
    PMMVAD Vad;
    PVOID CurrentVa;

    /* Get the base address and align the start address */
    *EndAddress = (PUCHAR)*BaseAddress + *RegionSize;
    *EndAddress = ALIGN_UP_POINTER_BY(*EndAddress, PAGE_SIZE);
    *BaseAddress = ALIGN_DOWN_POINTER_BY(*BaseAddress, PAGE_SIZE);

    /* First loop and check all VADs */
    CurrentVa = *BaseAddress;
    while (CurrentVa < *EndAddress)
    {
        /* Get VAD */
        Vad = MiLocateAddress(CurrentVa);
        if (Vad == NULL)
        {
            return STATUS_ACCESS_VIOLATION;
        }

        /* Check VAD type */
        if ((Vad->u.VadFlags.VadType != VadNone) &&
            (Vad->u.VadFlags.VadType != VadImageMap) &&
            (Vad->u.VadFlags.VadType != VadWriteWatch))
        {
            *EndAddress = CurrentVa;
            *RegionSize = (PUCHAR)*EndAddress - (PUCHAR)*BaseAddress;
            return STATUS_INCOMPATIBLE_FILE_MAP;
        }

        CurrentVa = (PVOID)((Vad->EndingVpn + 1) << PAGE_SHIFT);
    }

    *RegionSize = (PUCHAR)*EndAddress - (PUCHAR)*BaseAddress;
    return STATUS_SUCCESS;
}

static
NTSTATUS
MiLockVirtualMemory(
    IN OUT PVOID *BaseAddress,
    IN OUT PSIZE_T RegionSize,
    IN ULONG MapType)
{
    PEPROCESS CurrentProcess;
    PMMSUPPORT AddressSpace;
    PVOID CurrentVa, EndAddress;
    PMMPTE PointerPte, LastPte;
    PMMPDE PointerPde;
#if (_MI_PAGING_LEVELS >= 3)
    PMMPDE PointerPpe;
#endif
#if (_MI_PAGING_LEVELS == 4)
    PMMPDE PointerPxe;
#endif
    PMMPFN Pfn1;
    NTSTATUS Status, TempStatus;

    /* Lock the address space */
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);

    /* Make sure we still have an address space */
    CurrentProcess = PsGetCurrentProcess();
    if (CurrentProcess->VmDeleted)
    {
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto Cleanup;
    }

    /* Check the VADs in the requested range */
    Status = MiCheckVadsForLockOperation(BaseAddress, RegionSize, &EndAddress);
    if (!NT_SUCCESS(Status))
    {
        goto Cleanup;
    }

    /* Enter SEH for probing */
    _SEH2_TRY
    {
        /* Loop all pages and probe them */
        CurrentVa = *BaseAddress;
        while (CurrentVa < EndAddress)
        {
            (void)(*(volatile CHAR*)CurrentVa);
            CurrentVa = (PUCHAR)CurrentVa + PAGE_SIZE;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        goto Cleanup;
    }
    _SEH2_END;

    /* All pages were accessible, since we hold the address space lock, nothing
       can be de-committed. Assume success for now. */
    Status = STATUS_SUCCESS;

    /* Get the PTE and PDE */
    PointerPte = MiAddressToPte(*BaseAddress);
    PointerPde = MiAddressToPde(*BaseAddress);
#if (_MI_PAGING_LEVELS >= 3)
    PointerPpe = MiAddressToPpe(*BaseAddress);
#endif
#if (_MI_PAGING_LEVELS == 4)
    PointerPxe = MiAddressToPxe(*BaseAddress);
#endif

    /* Get the last PTE */
    LastPte = MiAddressToPte((PVOID)((ULONG_PTR)EndAddress - 1));

    /* Lock the process working set */
    MiLockProcessWorkingSet(CurrentProcess, PsGetCurrentThread());

    /* Loop the pages */
    do
    {
        /* Check for a page that is not accessible */
        while (
#if (_MI_PAGING_LEVELS == 4)
               (PointerPxe->u.Hard.Valid == 0) ||
#endif
#if (_MI_PAGING_LEVELS >= 3)
               (PointerPpe->u.Hard.Valid == 0) ||
#endif
               (PointerPde->u.Hard.Valid == 0) ||
               (PointerPte->u.Hard.Valid == 0))
        {
            /* Release process working set */
            MiUnlockProcessWorkingSet(CurrentProcess, PsGetCurrentThread());

            /* Access the page */
            CurrentVa = MiPteToAddress(PointerPte);

            //HACK: Pass a placeholder TrapInformation so the fault handler knows we're unlocked
            TempStatus = MmAccessFault(TRUE, CurrentVa, KernelMode, (PVOID)(ULONG_PTR)0xBADBADA3BADBADA3ULL);
            if (!NT_SUCCESS(TempStatus))
            {
                // This should only happen, when remote backing storage is not accessible
                ASSERT(FALSE);
                Status = TempStatus;
                goto Cleanup;
            }

            /* Lock the process working set */
            MiLockProcessWorkingSet(CurrentProcess, PsGetCurrentThread());
        }

        /* Get the PFN */
        Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
        ASSERT(Pfn1 != NULL);

        /* Check the previous lock status */
        if (MI_IS_LOCKED_VA(Pfn1, MapType))
        {
            Status = STATUS_WAS_LOCKED;
        }

        /* Lock it */
        MI_LOCK_VA(Pfn1, MapType);

        /* Go to the next PTE */
        PointerPte++;

        /* Check if we're on a PDE boundary */
        if (MiIsPteOnPdeBoundary(PointerPte)) PointerPde++;
#if (_MI_PAGING_LEVELS >= 3)
        if (MiIsPteOnPpeBoundary(PointerPte)) PointerPpe++;
#endif
#if (_MI_PAGING_LEVELS == 4)
        if (MiIsPteOnPxeBoundary(PointerPte)) PointerPxe++;
#endif
    } while (PointerPte <= LastPte);

    /* Release process working set */
    MiUnlockProcessWorkingSet(CurrentProcess, PsGetCurrentThread());

Cleanup:
    /* Unlock address space */
    MmUnlockAddressSpace(AddressSpace);

    return Status;
}

NTSTATUS
NTAPI
NtLockVirtualMemory(IN HANDLE ProcessHandle,
                    IN OUT PVOID *BaseAddress,
                    IN OUT PSIZE_T NumberOfBytesToLock,
                    IN ULONG MapType)
{
    PEPROCESS Process;
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    NTSTATUS Status;
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PVOID CapturedBaseAddress;
    SIZE_T CapturedBytesToLock;
    PAGED_CODE();

    //
    // Validate flags
    //
    if ((MapType & ~(MAP_PROCESS | MAP_SYSTEM)))
    {
        //
        // Invalid set of flags
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // At least one flag must be specified
    //
    if (!(MapType & (MAP_PROCESS | MAP_SYSTEM)))
    {
        //
        // No flag given
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // Enter SEH for probing
    //
    _SEH2_TRY
    {
        //
        // Validate output data
        //
        ProbeForWritePointer(BaseAddress);
        ProbeForWriteSize_t(NumberOfBytesToLock);

        //
        // Capture it
        //
        CapturedBaseAddress = *BaseAddress;
        CapturedBytesToLock = *NumberOfBytesToLock;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        //
        // Get exception code
        //
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    //
    // Catch illegal base address
    //
    if (CapturedBaseAddress > MM_HIGHEST_USER_ADDRESS) return STATUS_INVALID_PARAMETER;

    //
    // Catch illegal region size
    //
    if ((MmUserProbeAddress - (ULONG_PTR)CapturedBaseAddress) < CapturedBytesToLock)
    {
        //
        // Fail
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // 0 is also illegal
    //
    if (!CapturedBytesToLock) return STATUS_INVALID_PARAMETER;

    //
    // Get a reference to the process
    //
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_VM_OPERATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)(&Process),
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    //
    // Check if this is is system-mapped
    //
    if (MapType & MAP_SYSTEM)
    {
        //
        // Check for required privilege
        //
        if (!SeSinglePrivilegeCheck(SeLockMemoryPrivilege, PreviousMode))
        {
            //
            // Fail: Don't have it
            //
            ObDereferenceObject(Process);
            return STATUS_PRIVILEGE_NOT_HELD;
        }
    }

    //
    // Check if we should attach
    //
    if (CurrentProcess != Process)
    {
        //
        // Do it
        //
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    //
    // Call the internal function
    //
    Status = MiLockVirtualMemory(&CapturedBaseAddress,
                                 &CapturedBytesToLock,
                                 MapType);

    //
    // Detach if needed
    //
    if (Attached) KeUnstackDetachProcess(&ApcState);

    //
    // Release reference
    //
    ObDereferenceObject(Process);

    //
    // Enter SEH to return data
    //
    _SEH2_TRY
    {
        //
        // Return data to user
        //
        *BaseAddress = CapturedBaseAddress;
        *NumberOfBytesToLock = CapturedBytesToLock;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        //
        // Get exception code
        //
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    //
    // Return status
    //
    return Status;
}


static
NTSTATUS
MiUnlockVirtualMemory(
    IN OUT PVOID *BaseAddress,
    IN OUT PSIZE_T RegionSize,
    IN ULONG MapType)
{
    PEPROCESS CurrentProcess;
    PMMSUPPORT AddressSpace;
    PVOID EndAddress;
    PMMPTE PointerPte, LastPte;
    PMMPDE PointerPde;
#if (_MI_PAGING_LEVELS >= 3)
    PMMPDE PointerPpe;
#endif
#if (_MI_PAGING_LEVELS == 4)
    PMMPDE PointerPxe;
#endif
    PMMPFN Pfn1;
    NTSTATUS Status;

    /* Lock the address space */
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);

    /* Make sure we still have an address space */
    CurrentProcess = PsGetCurrentProcess();
    if (CurrentProcess->VmDeleted)
    {
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto Cleanup;
    }

    /* Check the VADs in the requested range */
    Status = MiCheckVadsForLockOperation(BaseAddress, RegionSize, &EndAddress);

    /* Note: only bail out, if we hit an area without a VAD. If we hit an
       incompatible VAD we continue, like Windows does */
    if (Status == STATUS_ACCESS_VIOLATION)
    {
        Status = STATUS_NOT_LOCKED;
        goto Cleanup;
    }

    /* Get the PTE and PDE */
    PointerPte = MiAddressToPte(*BaseAddress);
    PointerPde = MiAddressToPde(*BaseAddress);
#if (_MI_PAGING_LEVELS >= 3)
    PointerPpe = MiAddressToPpe(*BaseAddress);
#endif
#if (_MI_PAGING_LEVELS == 4)
    PointerPxe = MiAddressToPxe(*BaseAddress);
#endif

    /* Get the last PTE */
    LastPte = MiAddressToPte((PVOID)((ULONG_PTR)EndAddress - 1));

    /* Lock the process working set */
    MiLockProcessWorkingSet(CurrentProcess, PsGetCurrentThread());

    /* Loop the pages */
    do
    {
        /* Check for a page that is not present */
        if (
#if (_MI_PAGING_LEVELS == 4)
               (PointerPxe->u.Hard.Valid == 0) ||
#endif
#if (_MI_PAGING_LEVELS >= 3)
               (PointerPpe->u.Hard.Valid == 0) ||
#endif
               (PointerPde->u.Hard.Valid == 0) ||
               (PointerPte->u.Hard.Valid == 0))
        {
            /* Remember it, but keep going */
            Status = STATUS_NOT_LOCKED;
        }
        else
        {
            /* Get the PFN */
            Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
            ASSERT(Pfn1 != NULL);

            /* Check if all of the requested locks are present */
            if (((MapType & MAP_SYSTEM) && !MI_IS_LOCKED_VA(Pfn1, MAP_SYSTEM)) ||
                ((MapType & MAP_PROCESS) && !MI_IS_LOCKED_VA(Pfn1, MAP_PROCESS)))
            {
                /* Remember it, but keep going */
                Status = STATUS_NOT_LOCKED;

                /* Check if no lock is present */
                if (!MI_IS_LOCKED_VA(Pfn1, MAP_PROCESS | MAP_SYSTEM))
                {
                    DPRINT1("FIXME: Should remove the page from WS\n");
                }
            }
        }

        /* Go to the next PTE */
        PointerPte++;

        /* Check if we're on a PDE boundary */
        if (MiIsPteOnPdeBoundary(PointerPte)) PointerPde++;
#if (_MI_PAGING_LEVELS >= 3)
        if (MiIsPteOnPpeBoundary(PointerPte)) PointerPpe++;
#endif
#if (_MI_PAGING_LEVELS == 4)
        if (MiIsPteOnPxeBoundary(PointerPte)) PointerPxe++;
#endif
    } while (PointerPte <= LastPte);

    /* Check if we hit a page that was not locked */
    if (Status == STATUS_NOT_LOCKED)
    {
        goto CleanupWithWsLock;
    }

    /* All pages in the region were locked, so unlock them all */

    /* Get the PTE and PDE */
    PointerPte = MiAddressToPte(*BaseAddress);
    PointerPde = MiAddressToPde(*BaseAddress);
#if (_MI_PAGING_LEVELS >= 3)
    PointerPpe = MiAddressToPpe(*BaseAddress);
#endif
#if (_MI_PAGING_LEVELS == 4)
    PointerPxe = MiAddressToPxe(*BaseAddress);
#endif

    /* Loop the pages */
    do
    {
        /* Unlock it */
        Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
        MI_UNLOCK_VA(Pfn1, MapType);

        /* Go to the next PTE */
        PointerPte++;

        /* Check if we're on a PDE boundary */
        if (MiIsPteOnPdeBoundary(PointerPte)) PointerPde++;
#if (_MI_PAGING_LEVELS >= 3)
        if (MiIsPteOnPpeBoundary(PointerPte)) PointerPpe++;
#endif
#if (_MI_PAGING_LEVELS == 4)
        if (MiIsPteOnPxeBoundary(PointerPte)) PointerPxe++;
#endif
    } while (PointerPte <= LastPte);

    /* Everything is done */
    Status = STATUS_SUCCESS;

CleanupWithWsLock:

    /* Release process working set */
    MiUnlockProcessWorkingSet(CurrentProcess, PsGetCurrentThread());

Cleanup:
    /* Unlock address space */
    MmUnlockAddressSpace(AddressSpace);

    return Status;
}


NTSTATUS
NTAPI
NtUnlockVirtualMemory(IN HANDLE ProcessHandle,
                      IN OUT PVOID *BaseAddress,
                      IN OUT PSIZE_T NumberOfBytesToUnlock,
                      IN ULONG MapType)
{
    PEPROCESS Process;
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    NTSTATUS Status;
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PVOID CapturedBaseAddress;
    SIZE_T CapturedBytesToUnlock;
    PAGED_CODE();

    //
    // Validate flags
    //
    if ((MapType & ~(MAP_PROCESS | MAP_SYSTEM)))
    {
        //
        // Invalid set of flags
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // At least one flag must be specified
    //
    if (!(MapType & (MAP_PROCESS | MAP_SYSTEM)))
    {
        //
        // No flag given
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // Enter SEH for probing
    //
    _SEH2_TRY
    {
        //
        // Validate output data
        //
        ProbeForWritePointer(BaseAddress);
        ProbeForWriteSize_t(NumberOfBytesToUnlock);

        //
        // Capture it
        //
        CapturedBaseAddress = *BaseAddress;
        CapturedBytesToUnlock = *NumberOfBytesToUnlock;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        //
        // Get exception code
        //
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    //
    // Catch illegal base address
    //
    if (CapturedBaseAddress > MM_HIGHEST_USER_ADDRESS) return STATUS_INVALID_PARAMETER;

    //
    // Catch illegal region size
    //
    if ((MmUserProbeAddress - (ULONG_PTR)CapturedBaseAddress) < CapturedBytesToUnlock)
    {
        //
        // Fail
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // 0 is also illegal
    //
    if (!CapturedBytesToUnlock) return STATUS_INVALID_PARAMETER;

    //
    // Get a reference to the process
    //
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_VM_OPERATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)(&Process),
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    //
    // Check if this is is system-mapped
    //
    if (MapType & MAP_SYSTEM)
    {
        //
        // Check for required privilege
        //
        if (!SeSinglePrivilegeCheck(SeLockMemoryPrivilege, PreviousMode))
        {
            //
            // Fail: Don't have it
            //
            ObDereferenceObject(Process);
            return STATUS_PRIVILEGE_NOT_HELD;
        }
    }

    //
    // Check if we should attach
    //
    if (CurrentProcess != Process)
    {
        //
        // Do it
        //
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    //
    // Call the internal function
    //
    Status = MiUnlockVirtualMemory(&CapturedBaseAddress,
                                   &CapturedBytesToUnlock,
                                   MapType);

    //
    // Detach if needed
    //
    if (Attached) KeUnstackDetachProcess(&ApcState);

    //
    // Release reference
    //
    ObDereferenceObject(Process);

    //
    // Enter SEH to return data
    //
    _SEH2_TRY
    {
        //
        // Return data to user
        //
        *BaseAddress = CapturedBaseAddress;
        *NumberOfBytesToUnlock = CapturedBytesToUnlock;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        //
        // Get exception code
        //
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    //
    // Return status
    //
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtFlushVirtualMemory(IN HANDLE ProcessHandle,
                     IN OUT PVOID *BaseAddress,
                     IN OUT PSIZE_T NumberOfBytesToFlush,
                     OUT PIO_STATUS_BLOCK IoStatusBlock)
{
    PEPROCESS Process;
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PVOID CapturedBaseAddress;
    SIZE_T CapturedBytesToFlush;
    IO_STATUS_BLOCK LocalStatusBlock;
    PAGED_CODE();

    //
    // Check if we came from user mode
    //
    if (PreviousMode != KernelMode)
    {
        //
        // Enter SEH for probing
        //
        _SEH2_TRY
        {
            //
            // Validate all outputs
            //
            ProbeForWritePointer(BaseAddress);
            ProbeForWriteSize_t(NumberOfBytesToFlush);
            ProbeForWriteIoStatusBlock(IoStatusBlock);

            //
            // Capture them
            //
            CapturedBaseAddress = *BaseAddress;
            CapturedBytesToFlush = *NumberOfBytesToFlush;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            //
            // Get exception code
            //
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        //
        // Capture directly
        //
        CapturedBaseAddress = *BaseAddress;
        CapturedBytesToFlush = *NumberOfBytesToFlush;
    }

    //
    // Catch illegal base address
    //
    if (CapturedBaseAddress > MM_HIGHEST_USER_ADDRESS) return STATUS_INVALID_PARAMETER;

    //
    // Catch illegal region size
    //
    if ((MmUserProbeAddress - (ULONG_PTR)CapturedBaseAddress) < CapturedBytesToFlush)
    {
        //
        // Fail
        //
        return STATUS_INVALID_PARAMETER;
    }

    //
    // Get a reference to the process
    //
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_VM_OPERATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)(&Process),
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    //
    // Do it
    //
    Status = MmFlushVirtualMemory(Process,
                                  &CapturedBaseAddress,
                                  &CapturedBytesToFlush,
                                  &LocalStatusBlock);

    //
    // Release reference
    //
    ObDereferenceObject(Process);

    //
    // Enter SEH to return data
    //
    _SEH2_TRY
    {
        //
        // Return data to user
        //
        *BaseAddress = PAGE_ALIGN(CapturedBaseAddress);
        *NumberOfBytesToFlush = 0;
        *IoStatusBlock = LocalStatusBlock;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    _SEH2_END;

    //
    // Return status
    //
    return Status;
}

/*
 * @unimplemented
 */
NTSTATUS
NTAPI
NtGetWriteWatch(IN HANDLE ProcessHandle,
                IN ULONG Flags,
                IN PVOID BaseAddress,
                IN SIZE_T RegionSize,
                IN PVOID *UserAddressArray,
                OUT PULONG_PTR EntriesInUserAddressArray,
                OUT PULONG Granularity)
{
    PEPROCESS Process;
    NTSTATUS Status;
    PVOID EndAddress;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ULONG_PTR CapturedEntryCount;
    PAGED_CODE();

    //
    // Check if we came from user mode
    //
    if (PreviousMode != KernelMode)
    {
        //
        // Enter SEH for probing
        //
        _SEH2_TRY
        {
            //
            // Catch illegal base address
            //
            if (BaseAddress > MM_HIGHEST_USER_ADDRESS) _SEH2_YIELD(return STATUS_INVALID_PARAMETER_2);

            //
            // Catch illegal region size
            //
            if ((MmUserProbeAddress - (ULONG_PTR)BaseAddress) < RegionSize)
            {
                //
                // Fail
                //
                _SEH2_YIELD(return STATUS_INVALID_PARAMETER_3);
            }

            //
            // Validate all data
            //
            ProbeForWriteSize_t(EntriesInUserAddressArray);
            ProbeForWriteUlong(Granularity);

            //
            // Capture them
            //
            CapturedEntryCount = *EntriesInUserAddressArray;

            //
            // Must have a count
            //
            if (CapturedEntryCount == 0) _SEH2_YIELD(return STATUS_INVALID_PARAMETER_5);

            //
            // Can't be larger than the maximum
            //
            if (CapturedEntryCount > (MAXULONG_PTR / sizeof(ULONG_PTR)))
            {
                //
                // Fail
                //
                _SEH2_YIELD(return STATUS_INVALID_PARAMETER_5);
            }

            //
            // Probe the actual array
            //
            ProbeForWrite(UserAddressArray,
                          CapturedEntryCount * sizeof(PVOID),
                          sizeof(PVOID));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            //
            // Get exception code
            //
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        //
        // Capture directly
        //
        CapturedEntryCount = *EntriesInUserAddressArray;
        ASSERT(CapturedEntryCount != 0);
    }

    //
    // Check if this is a local request
    //
    if (ProcessHandle == NtCurrentProcess())
    {
        //
        // No need to reference the process
        //
        Process = PsGetCurrentProcess();
    }
    else
    {
        //
        // Reference the target
        //
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_OPERATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID *)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }

    //
    // Compute the last address and validate it
    //
    EndAddress = (PVOID)((ULONG_PTR)BaseAddress + RegionSize - 1);
    if (BaseAddress > EndAddress)
    {
        //
        // Fail
        //
        if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);
        return STATUS_INVALID_PARAMETER_4;
    }

    //
    // Oops :(
    //
    UNIMPLEMENTED;

    //
    // Dereference if needed
    //
    if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);

    //
    // Enter SEH to return data
    //
    _SEH2_TRY
    {
        //
        // Return data to user
        //
        *EntriesInUserAddressArray = 0;
        *Granularity = PAGE_SIZE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        //
        // Get exception code
        //
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    //
    // Return success
    //
    return STATUS_SUCCESS;
}

/*
 * @unimplemented
 */
NTSTATUS
NTAPI
NtResetWriteWatch(IN HANDLE ProcessHandle,
                  IN PVOID BaseAddress,
                  IN SIZE_T RegionSize)
{
    PVOID EndAddress;
    PEPROCESS Process;
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ASSERT (KeGetCurrentIrql() == PASSIVE_LEVEL);

    //
    // Catch illegal base address
    //
    if (BaseAddress > MM_HIGHEST_USER_ADDRESS) return STATUS_INVALID_PARAMETER_2;

    //
    // Catch illegal region size
    //
    if ((MmUserProbeAddress - (ULONG_PTR)BaseAddress) < RegionSize)
    {
        //
        // Fail
        //
        return STATUS_INVALID_PARAMETER_3;
    }

    //
    // Check if this is a local request
    //
    if (ProcessHandle == NtCurrentProcess())
    {
        //
        // No need to reference the process
        //
        Process = PsGetCurrentProcess();
    }
    else
    {
        //
        // Reference the target
        //
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_OPERATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID *)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }

    //
    // Compute the last address and validate it
    //
    EndAddress = (PVOID)((ULONG_PTR)BaseAddress + RegionSize - 1);
    if (BaseAddress > EndAddress)
    {
        //
        // Fail
        //
        if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);
        return STATUS_INVALID_PARAMETER_3;
    }

    //
    // Oops :(
    //
    UNIMPLEMENTED;

    //
    // Dereference if needed
    //
    if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);

    //
    // Return success
    //
    return STATUS_SUCCESS;
}

/* One address of a working set query and what is found there, laid out as PSAPI_WORKING_SET_EX_INFORMATION */
typedef struct _MI_WORKING_SET_EX_ENTRY
{
    PVOID VirtualAddress;
    ULONG_PTR VirtualAttributes;
} MI_WORKING_SET_EX_ENTRY, *PMI_WORKING_SET_EX_ENTRY;

#define MI_WS_EX_VALID              0x1
#define MI_WS_EX_SHARE_COUNT_SHIFT  1
#define MI_WS_EX_PROTECTION_SHIFT   4
#define MI_WS_EX_SHARED             0x8000

/* Entries looked up per attach; the caller's buffer cannot be reached while attached */
#define MI_WS_EX_CHUNK              256

/* Where a page of the current process stands; the working set lock must be held */
static
ULONG_PTR
MiQueryWorkingSetExAttributes(
    _In_ PVOID Address)
{
    PMMPTE PointerPte;
    MMPTE TempPte;
    PMMPFN Pfn;
    ULONG_PTR Attributes;
    ULONG ShareCount;

    if (Address > MM_HIGHEST_USER_ADDRESS)
        return 0;

    /* Each level has to be there before the next can be read */
#if (_MI_PAGING_LEVELS == 4)
    if (!MiAddressToPxe(Address)->u.Hard.Valid)
        return 0;
#endif
#if (_MI_PAGING_LEVELS >= 3)
    if (!MiAddressToPpe(Address)->u.Hard.Valid)
        return 0;
#endif
    if (!MiAddressToPde(Address)->u.Hard.Valid)
        return 0;

    PointerPte = MiAddressToPte(Address);
    TempPte = *PointerPte;
    if (!TempPte.u.Hard.Valid)
        return 0;

    Attributes = MI_WS_EX_VALID;
    Attributes |= (ULONG_PTR)(MiGetPageProtection(PointerPte) & 0x7FF) << MI_WS_EX_PROTECTION_SHIFT;

    Pfn = MI_PFN_ELEMENT(PFN_FROM_PTE(&TempPte));
    if (Pfn->u3.e1.PrototypePte)
    {
        ShareCount = min(Pfn->u2.ShareCount, 7);
        Attributes |= MI_WS_EX_SHARED | ((ULONG_PTR)ShareCount << MI_WS_EX_SHARE_COUNT_SHIFT);
    }
    return Attributes;
}

/**
 * @brief
 * Tells for each address the caller lists whether its page is in the process' working set,
 * with its protection and whether it is shared.
 */
static
NTSTATUS
MiQueryWorkingSetEx(
    _In_ HANDLE ProcessHandle,
    _Inout_updates_bytes_(Length) PVOID Information,
    _In_ SIZE_T Length,
    _Out_opt_ PSIZE_T ReturnLength)
{
    PMI_WORKING_SET_EX_ENTRY UserEntries = Information;
    PMI_WORKING_SET_EX_ENTRY Entries;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PETHREAD CurrentThread = PsGetCurrentThread();
    SIZE_T Count = Length / sizeof(*Entries);
    SIZE_T Done, Chunk, Index;
    PEPROCESS Process;
    KAPC_STATE ApcState;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_QUERY_INFORMATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Entries = ExAllocatePoolWithTag(PagedPool, MI_WS_EX_CHUNK * sizeof(*Entries), TAG_MM);
    if (!Entries)
    {
        ObDereferenceObject(Process);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Done = 0; Done < Count && NT_SUCCESS(Status); Done += Chunk)
    {
        Chunk = min(Count - Done, MI_WS_EX_CHUNK);

        _SEH2_TRY
        {
            RtlCopyMemory(Entries, &UserEntries[Done], Chunk * sizeof(*Entries));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
            break;

        KeStackAttachProcess(&Process->Pcb, &ApcState);
        MiLockProcessWorkingSetShared(Process, CurrentThread);
        for (Index = 0; Index < Chunk; Index++)
            Entries[Index].VirtualAttributes = MiQueryWorkingSetExAttributes(Entries[Index].VirtualAddress);
        MiUnlockProcessWorkingSetShared(Process, CurrentThread);
        KeUnstackDetachProcess(&ApcState);

        _SEH2_TRY
        {
            RtlCopyMemory(&UserEntries[Done], Entries, Chunk * sizeof(*Entries));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    ExFreePoolWithTag(Entries, TAG_MM);
    ObDereferenceObject(Process);

    if (NT_SUCCESS(Status) && ReturnLength)
    {
        _SEH2_TRY
        {
            *ReturnLength = Length;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    return Status;
}

NTSTATUS
NTAPI
NtQueryVirtualMemory(IN HANDLE ProcessHandle,
                     IN PVOID BaseAddress,
                     IN MEMORY_INFORMATION_CLASS MemoryInformationClass,
                     OUT PVOID MemoryInformation,
                     IN SIZE_T MemoryInformationLength,
                     OUT PSIZE_T ReturnLength)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KPROCESSOR_MODE PreviousMode;

    DPRINT("Querying class %d about address: %p\n", MemoryInformationClass, BaseAddress);

    /* Bail out if the address is invalid */
    if (BaseAddress > MM_HIGHEST_USER_ADDRESS) return STATUS_INVALID_PARAMETER;

    /* Probe return buffer */
    PreviousMode =  ExGetPreviousMode();
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(MemoryInformation,
                          MemoryInformationLength,
                          sizeof(ULONG_PTR));

            if (ReturnLength) ProbeForWriteSize_t(ReturnLength);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
    }

    switch(MemoryInformationClass)
    {
        case MemoryWorkingSetExList:
            if (MemoryInformationLength < sizeof(MI_WORKING_SET_EX_ENTRY))
                return STATUS_INFO_LENGTH_MISMATCH;
            Status = MiQueryWorkingSetEx(ProcessHandle,
                                         MemoryInformation,
                                         MemoryInformationLength,
                                         ReturnLength);
            break;

        case MemoryBasicInformation:
            /* Validate the size information of the class */
            if (MemoryInformationLength < sizeof(MEMORY_BASIC_INFORMATION))
            {
                /* The size is invalid */
                return STATUS_INFO_LENGTH_MISMATCH;
            }
            Status = MiQueryMemoryBasicInformation(ProcessHandle,
                                                   BaseAddress,
                                                   MemoryInformation,
                                                   MemoryInformationLength,
                                                   ReturnLength);
            break;

        case MemorySectionName:
            /* Validate the size information of the class */
            if (MemoryInformationLength < sizeof(MEMORY_SECTION_NAME))
            {
                /* The size is invalid */
                return STATUS_INFO_LENGTH_MISMATCH;
            }
            Status = MiQueryMemorySectionName(ProcessHandle,
                                              BaseAddress,
                                              MemoryInformation,
                                              MemoryInformationLength,
                                              ReturnLength);
            break;
        case MemoryWorkingSetList:
        case MemoryBasicVlmInformation:
        default:
            DPRINT1("Unhandled memory information class %d\n", MemoryInformationClass);
            break;
    }

    return Status;
}

/**
 * @brief Turns a placeholder into a private allocation of exactly the same range.
 *
 * @param[in] Process
 * Current process, its address space locked.
 *
 * @param[in] StartingAddress
 * Base of the placeholder.
 *
 * @param[in] EndingAddress
 * Last byte of the placeholder.
 *
 * @param[in] AllocationType
 * MEM_COMMIT commits every page of the allocation.
 *
 * @param[in] ProtectionMask
 * Protection of the allocation.
 *
 * @return STATUS_CONFLICTING_ADDRESSES when the range is not exactly one placeholder.
 */
static
NTSTATUS
MiReplacePlaceholder(
    _In_ PEPROCESS Process,
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress,
    _In_ ULONG AllocationType,
    _In_ ULONG ProtectionMask)
{
    PMMVAD Vad;
    PFN_NUMBER PageCount;
    PETHREAD CurrentThread = PsGetCurrentThread();

    if (Process->VmDeleted)
        return STATUS_PROCESS_IS_TERMINATING;

    Vad = MiLocateAddress((PVOID)StartingAddress);
    if (!Vad ||
        !Vad->u.VadFlags.Placeholder ||
        ((Vad->StartingVpn << PAGE_SHIFT) != StartingAddress) ||
        (Vad->EndingVpn != (EndingAddress >> PAGE_SHIFT)))
    {
        DPRINT1("No placeholder at %p to %p\n", (PVOID)StartingAddress, (PVOID)EndingAddress);
        return STATUS_CONFLICTING_ADDRESSES;
    }

    /* Committed pages are charged up front, like for any new committed allocation */
    PageCount = Vad->EndingVpn - Vad->StartingVpn + 1;
    if (AllocationType & MEM_COMMIT)
    {
        if (!MiChargeCommitment(PageCount))
            return STATUS_COMMITMENT_LIMIT;

        Process->CommitCharge += PageCount;
        if (Process->CommitCharge > Process->CommitChargePeak)
            Process->CommitChargePeak = Process->CommitCharge;
    }

    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
    if (AllocationType & MEM_COMMIT)
    {
        Vad->u.VadFlags.MemCommit = 1;
        Vad->u.VadFlags.CommitCharge = PageCount;
    }
    Vad->u.VadFlags.Protection = ProtectionMask;
    Vad->u.VadFlags.Placeholder = 0;
    Vad->u.VadFlags.ReplacedPlaceholder = 1;
    MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);

    return STATUS_SUCCESS;
}

/**
 * @brief Merges adjacent placeholders that exactly cover a range into the first of them.
 *
 * @param[in] Process
 * Current process, its address space locked.
 *
 * @param[in] StartingVpn
 * First page of the first placeholder.
 *
 * @param[in] EndingVpn
 * Last page of the last placeholder.
 *
 * @return STATUS_CONFLICTING_ADDRESSES when anything but placeholders is in the range,
 * or a placeholder sticks out of it.
 */
static
NTSTATUS
MiCoalescePlaceholders(
    _In_ PEPROCESS Process,
    _In_ ULONG_PTR StartingVpn,
    _In_ ULONG_PTR EndingVpn)
{
    PMMVAD FirstVad, Vad, NextVad;
    PETHREAD CurrentThread = PsGetCurrentThread();

    FirstVad = MiLocateAddress((PVOID)(StartingVpn << PAGE_SHIFT));
    if (!FirstVad || (FirstVad->StartingVpn != StartingVpn))
        return STATUS_CONFLICTING_ADDRESSES;

    /* Walk the range first, nothing changes unless all of it can be merged */
    Vad = FirstVad;
    while (TRUE)
    {
        if (!Vad->u.VadFlags.Placeholder)
            return STATUS_CONFLICTING_ADDRESSES;

        if (Vad->EndingVpn >= EndingVpn)
            break;

        NextVad = (PMMVAD)MiGetNextNode((PMMADDRESS_NODE)Vad);
        if (!NextVad || (NextVad->StartingVpn != Vad->EndingVpn + 1))
            return STATUS_CONFLICTING_ADDRESSES;

        Vad = NextVad;
    }

    if (Vad->EndingVpn != EndingVpn)
        return STATUS_CONFLICTING_ADDRESSES;

    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
    while (FirstVad->EndingVpn != EndingVpn)
    {
        Vad = (PMMVAD)MiGetNextNode((PMMADDRESS_NODE)FirstVad);
        ASSERT(Vad->StartingVpn == FirstVad->EndingVpn + 1);

        MiRemoveNode((PMMADDRESS_NODE)Vad, &Process->VadRoot);
        FirstVad->EndingVpn = Vad->EndingVpn;
        MiFreePlaceholderVad(Process, Vad);
    }
    MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);

    return STATUS_SUCCESS;
}

/**
 * @brief Splits the pages of a range off a placeholder into a placeholder of their own.
 *
 * @param[in] Process
 * Current process, its address space locked.
 *
 * @param[in,out] Vad
 * The placeholder holding the whole range.
 *
 * @param[in] StartingVpn
 * First page of the range.
 *
 * @param[in] EndingVpn
 * Last page of the range.
 *
 * @return STATUS_CONFLICTING_ADDRESSES when the range is the whole placeholder.
 */
static
NTSTATUS
MiSplitPlaceholder(
    _In_ PEPROCESS Process,
    _Inout_ PMMVAD Vad,
    _In_ ULONG_PTR StartingVpn,
    _In_ ULONG_PTR EndingVpn)
{
    PMMVAD Middle = NULL, Upper = NULL;
    NTSTATUS Status;
    PETHREAD CurrentThread = PsGetCurrentThread();

    ASSERT((StartingVpn >= Vad->StartingVpn) && (EndingVpn <= Vad->EndingVpn));

    if ((StartingVpn == Vad->StartingVpn) && (EndingVpn == Vad->EndingVpn))
        return STATUS_CONFLICTING_ADDRESSES;

    /* The range gets a VAD of its own unless it starts the placeholder */
    if (StartingVpn != Vad->StartingVpn)
    {
        Status = MiAllocatePlaceholderVad(Process, StartingVpn, EndingVpn, &Middle);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    /* So do the pages after it */
    if (EndingVpn != Vad->EndingVpn)
    {
        Status = MiAllocatePlaceholderVad(Process, EndingVpn + 1, Vad->EndingVpn, &Upper);
        if (!NT_SUCCESS(Status))
        {
            if (Middle)
                MiFreePlaceholderVad(Process, Middle);
            return Status;
        }
    }

    /* The original VAD keeps the pages in front */
    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
    Vad->EndingVpn = Middle ? (StartingVpn - 1) : EndingVpn;
    if (Middle)
        MiInsertVad(Middle, &Process->VadRoot);
    if (Upper)
        MiInsertVad(Upper, &Process->VadRoot);
    MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);

    return STATUS_SUCCESS;
}

/**
 * @brief Handles a release that keeps placeholders, the ones VirtualFree does with
 * MEM_PRESERVE_PLACEHOLDER or MEM_COALESCE_PLACEHOLDERS.
 *
 * @param[in] Process
 * Current process, its address space locked.
 *
 * @param[in,out] Vad
 * The VAD holding the first page of the range.
 *
 * @param[in] StartingAddress
 * First page of the range.
 *
 * @param[in] EndingAddress
 * Last byte of the range.
 *
 * @param[in] FreeType
 * MEM_RELEASE with one of the placeholder flags.
 *
 * @param[out] CommitReduction
 * Receives the pages given back by an allocation that became a placeholder again.
 *
 * @return STATUS_CONFLICTING_ADDRESSES when the range cannot be handled this way.
 */
static
NTSTATUS
MiReleaseKeepingPlaceholders(
    _In_ PEPROCESS Process,
    _Inout_ PMMVAD Vad,
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress,
    _In_ ULONG FreeType,
    _Out_ PLONG_PTR CommitReduction)
{
    ULONG_PTR StartingVpn = StartingAddress >> PAGE_SHIFT;
    ULONG_PTR EndingVpn = EndingAddress >> PAGE_SHIFT;
    PETHREAD CurrentThread = PsGetCurrentThread();

    *CommitReduction = 0;

    if (FreeType & MEM_COALESCE_PLACEHOLDERS)
        return MiCoalescePlaceholders(Process, StartingVpn, EndingVpn);

    ASSERT(FreeType & MEM_PRESERVE_PLACEHOLDER);
    if (EndingVpn > Vad->EndingVpn)
        return STATUS_CONFLICTING_ADDRESSES;

    if (Vad->u.VadFlags.Placeholder)
        return MiSplitPlaceholder(Process, Vad, StartingVpn, EndingVpn);

    /* Only a whole allocation that took the place of a placeholder can become one again */
    if (!Vad->u.VadFlags.ReplacedPlaceholder ||
        !Vad->u.VadFlags.PrivateMemory ||
        (Vad->u.VadFlags.VadType != VadNone) ||
        Vad->u.VadFlags.NoChange ||
        (StartingVpn != Vad->StartingVpn) ||
        (EndingVpn != Vad->EndingVpn))
    {
        return STATUS_CONFLICTING_ADDRESSES;
    }

    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
    MiDeleteVirtualAddresses(StartingAddress, EndingAddress, NULL);
    *CommitReduction = Vad->u.VadFlags.CommitCharge;
    Vad->u.VadFlags.CommitCharge = 0;
    Vad->u.VadFlags.MemCommit = 0;
    Vad->u.VadFlags.Protection = MM_NOACCESS;
    Vad->u.VadFlags.ReplacedPlaceholder = 0;
    Vad->u.VadFlags.Placeholder = 1;
    MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);

    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtAllocateVirtualMemory(IN HANDLE ProcessHandle,
                        IN OUT PVOID* UBaseAddress,
                        IN ULONG_PTR ZeroBits,
                        IN OUT PSIZE_T URegionSize,
                        IN ULONG AllocationType,
                        IN ULONG Protect)
{
    PEPROCESS Process;
    PMMVAD Vad = NULL, FoundVad;
    NTSTATUS Status;
    PMMSUPPORT AddressSpace;
    PVOID PBaseAddress;
    ULONG_PTR PRegionSize, StartingAddress, EndingAddress, Vpn;
    ULONG_PTR HighestAddress = (ULONG_PTR)MM_HIGHEST_VAD_ADDRESS;
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PETHREAD CurrentThread = PsGetCurrentThread();
    KAPC_STATE ApcState;
    ULONG ProtectionMask, QuotaCharge = 0, QuotaFree = 0, CompatibleMask;
    BOOLEAN Attached = FALSE, ChangeProtection = FALSE, QuotaCharged = FALSE;
    MMPTE TempPte;
    PMMPTE PointerPte, LastPte;
    PMMPDE PointerPde;
    TABLE_SEARCH_RESULT Result;
    PAGED_CODE();

    /* Check for valid Zero bits */
    if (ZeroBits > MI_MAX_ZERO_BITS)
    {
        DPRINT1("Too many zero bits\n");
        return STATUS_INVALID_PARAMETER_3;
    }

    /* Check for valid Allocation Types */
    if ((AllocationType & ~(MEM_COMMIT | MEM_RESERVE | MEM_RESET | MEM_RESET_UNDO | MEM_PHYSICAL |
                    MEM_TOP_DOWN | MEM_WRITE_WATCH | MEM_LARGE_PAGES | MEM_ROTATE |
                    MEM_RESERVE_PLACEHOLDER | MEM_REPLACE_PLACEHOLDER)))
    {
        DPRINT1("Invalid Allocation Type 0x%lx\n", AllocationType);
        return STATUS_INVALID_PARAMETER_5;
    }

    /* A rotate view is plain readable or writable memory, with any caching */
    if (AllocationType & MEM_ROTATE)
    {
        if (AllocationType & (MEM_RESET | MEM_PHYSICAL | MEM_WRITE_WATCH | MEM_LARGE_PAGES))
        {
            DPRINT1("Using illegal flags with MEM_ROTATE\n");
            return STATUS_INVALID_PARAMETER_5;
        }

        if (Protect & ~(PAGE_READONLY | PAGE_READWRITE | PAGE_NOCACHE | PAGE_WRITECOMBINE))
        {
            DPRINT1("MEM_ROTATE used with protection 0x%lx\n", Protect);
            return STATUS_INVALID_PAGE_PROTECTION;
        }
    }

    /* Check for at least one of these Allocation Types to be set */
    if (!(AllocationType & (MEM_COMMIT | MEM_RESERVE | MEM_RESET | MEM_RESET_UNDO)))
    {
        DPRINT1("No memory allocation base type\n");
        return STATUS_INVALID_PARAMETER_5;
    }

    /* MEM_RESET is an exclusive flag, make sure that is valid too */
    if ((AllocationType & MEM_RESET) && (AllocationType != MEM_RESET))
    {
        DPRINT1("Invalid use of MEM_RESET\n");
        return STATUS_INVALID_PARAMETER_5;
    }

    /* So is MEM_RESET_UNDO */
    if ((AllocationType & MEM_RESET_UNDO) && (AllocationType != MEM_RESET_UNDO))
    {
        DPRINT1("Invalid use of MEM_RESET_UNDO\n");
        return STATUS_INVALID_PARAMETER_5;
    }

    /* A placeholder only reserves inaccessible address space */
    if (AllocationType & MEM_RESERVE_PLACEHOLDER)
    {
        if (!(AllocationType & MEM_RESERVE) ||
            (AllocationType & ~(MEM_RESERVE | MEM_RESERVE_PLACEHOLDER | MEM_TOP_DOWN)))
        {
            DPRINT1("Invalid use of MEM_RESERVE_PLACEHOLDER\n");
            return STATUS_INVALID_PARAMETER_5;
        }

        if (Protect != PAGE_NOACCESS)
        {
            DPRINT1("MEM_RESERVE_PLACEHOLDER used without PAGE_NOACCESS\n");
            return STATUS_INVALID_PARAMETER_6;
        }
    }

    /* Replacing one makes a normal allocation of the same range, which may be committed */
    if ((AllocationType & MEM_REPLACE_PLACEHOLDER) &&
        (!(AllocationType & MEM_RESERVE) ||
         (AllocationType & ~(MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER))))
    {
        DPRINT1("Invalid use of MEM_REPLACE_PLACEHOLDER\n");
        return STATUS_INVALID_PARAMETER_5;
    }

    /* Check if large pages are being used */
    if (AllocationType & MEM_LARGE_PAGES)
    {
        /* Large page allocations MUST be committed */
        if (!(AllocationType & MEM_COMMIT))
        {
            DPRINT1("Must supply MEM_COMMIT with MEM_LARGE_PAGES\n");
            return STATUS_INVALID_PARAMETER_5;
        }

        /* These flags are not allowed with large page allocations */
        if (AllocationType & (MEM_PHYSICAL | MEM_RESET | MEM_WRITE_WATCH))
        {
            DPRINT1("Using illegal flags with MEM_LARGE_PAGES\n");
            return STATUS_INVALID_PARAMETER_5;
        }
    }

    /* MEM_WRITE_WATCH can only be used if MEM_RESERVE is also used */
    if ((AllocationType & MEM_WRITE_WATCH) && !(AllocationType & MEM_RESERVE))
    {
        DPRINT1("MEM_WRITE_WATCH used without MEM_RESERVE\n");
        return STATUS_INVALID_PARAMETER_5;
    }

    /* Check for valid MEM_PHYSICAL usage */
    if (AllocationType & MEM_PHYSICAL)
    {
        /* MEM_PHYSICAL can only be used if MEM_RESERVE is also used */
        if (!(AllocationType & MEM_RESERVE))
        {
            DPRINT1("MEM_PHYSICAL used without MEM_RESERVE\n");
            return STATUS_INVALID_PARAMETER_5;
        }

        /* Only these flags are allowed with MEM_PHYSIAL */
        if (AllocationType & ~(MEM_RESERVE | MEM_TOP_DOWN | MEM_PHYSICAL))
        {
            DPRINT1("Using illegal flags with MEM_PHYSICAL\n");
            return STATUS_INVALID_PARAMETER_5;
        }

        /* Then make sure PAGE_READWRITE is used */
        if (Protect != PAGE_READWRITE)
        {
            DPRINT1("MEM_PHYSICAL used without PAGE_READWRITE\n");
            return STATUS_INVALID_PARAMETER_6;
        }
    }

    /* Calculate the protection mask and make sure it's valid */
    ProtectionMask = MiMakeProtectionMask(Protect);
    if (ProtectionMask == MM_INVALID_PROTECTION)
    {
        DPRINT1("Invalid protection mask\n");
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    /* Enter SEH */
    _SEH2_TRY
    {
        /* Check for user-mode parameters */
        if (PreviousMode != KernelMode)
        {
            /* Make sure they are writable */
            ProbeForWritePointer(UBaseAddress);
            ProbeForWriteSize_t(URegionSize);
        }

        /* Capture their values */
        PBaseAddress = *UBaseAddress;
        PRegionSize = *URegionSize;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Return the exception code */
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Make sure the allocation isn't past the VAD area */
    if (PBaseAddress > MM_HIGHEST_VAD_ADDRESS)
    {
        DPRINT1("Virtual allocation base above User Space\n");
        return STATUS_INVALID_PARAMETER_2;
    }

    /* Make sure the allocation wouldn't overflow past the VAD area */
    if ((((ULONG_PTR)MM_HIGHEST_VAD_ADDRESS + 1) - (ULONG_PTR)PBaseAddress) < PRegionSize)
    {
        DPRINT1("Region size would overflow into kernel-memory\n");
        return STATUS_INVALID_PARAMETER_4;
    }

    /* Make sure there's a size specified */
    if (!PRegionSize)
    {
        DPRINT1("Region size is invalid (zero)\n");
        return STATUS_INVALID_PARAMETER_4;
    }

    /* A placeholder is only ever replaced where it is */
    if ((AllocationType & MEM_REPLACE_PLACEHOLDER) && !PBaseAddress)
    {
        DPRINT1("MEM_REPLACE_PLACEHOLDER used without an address\n");
        return STATUS_INVALID_PARAMETER_2;
    }

    //
    // If this is for the current process, just use PsGetCurrentProcess
    //
    if (ProcessHandle == NtCurrentProcess())
    {
        Process = CurrentProcess;
    }
    else
    {
        //
        // Otherwise, reference the process with VM rights and attach to it if
        // this isn't the current process. We must attach because we'll be touching
        // PTEs and PDEs that belong to user-mode memory, and also touching the
        // Working Set which is stored in Hyperspace.
        //
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_OPERATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;
        if (CurrentProcess != Process)
        {
            KeStackAttachProcess(&Process->Pcb, &ApcState);
            Attached = TRUE;
        }
    }

    DPRINT("NtAllocateVirtualMemory: Process 0x%p, Address 0x%p, Zerobits %lu , RegionSize 0x%x, Allocation type 0x%x, Protect 0x%x.\n",
        Process, PBaseAddress, ZeroBits, PRegionSize, AllocationType, Protect);

    //
    // Check for large page allocations and make sure that the required privilege
    // is being held, before attempting to handle them.
    //
    if ((AllocationType & MEM_LARGE_PAGES) &&
        !(SeSinglePrivilegeCheck(SeLockMemoryPrivilege, PreviousMode)))
    {
        /* Fail without it */
        DPRINT1("Privilege not held for MEM_LARGE_PAGES\n");
        Status = STATUS_PRIVILEGE_NOT_HELD;
        goto FailPathNoLock;
    }

    //
    // Fail on the things we don't yet support
    //
    if ((AllocationType & MEM_LARGE_PAGES) == MEM_LARGE_PAGES)
    {
        DPRINT1("MEM_LARGE_PAGES not supported\n");
        Status = STATUS_INVALID_PARAMETER;
        goto FailPathNoLock;
    }
    if ((AllocationType & MEM_PHYSICAL) == MEM_PHYSICAL)
    {
        DPRINT1("MEM_PHYSICAL not supported\n");
        Status = STATUS_INVALID_PARAMETER;
        goto FailPathNoLock;
    }
    if ((AllocationType & MEM_WRITE_WATCH) == MEM_WRITE_WATCH)
    {
        DPRINT1("MEM_WRITE_WATCH not supported\n");
        Status = STATUS_INVALID_PARAMETER;
        goto FailPathNoLock;
    }

    /* The placeholder VAD becomes the allocation, so its range never stops being reserved */
    if (AllocationType & MEM_REPLACE_PLACEHOLDER)
    {
        if (Protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY))
        {
            DPRINT1("Copy on write not allowed through this path\n");
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPathNoLock;
        }

        StartingAddress = (ULONG_PTR)PBaseAddress;
        EndingAddress = (StartingAddress + PRegionSize - 1) | (PAGE_SIZE - 1);
        PRegionSize = EndingAddress - StartingAddress + 1;

        AddressSpace = MmGetCurrentAddressSpace();
        MmLockAddressSpace(AddressSpace);
        Status = MiReplacePlaceholder(Process,
                                      StartingAddress,
                                      EndingAddress,
                                      AllocationType,
                                      ProtectionMask);
        goto FailPath;
    }

    //
    // Check if the caller is reserving memory, or committing memory and letting
    // us pick the base address
    //
    if (!(PBaseAddress) || (AllocationType & MEM_RESERVE))
    {
        //
        //  Do not allow COPY_ON_WRITE through this API
        //
        if (Protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY))
        {
            DPRINT1("Copy on write not allowed through this path\n");
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPathNoLock;
        }

        //
        // Does the caller have an address in mind, or is this a blind commit?
        //
        if (!PBaseAddress)
        {
            //
            // This is a blind commit, all we need is the region size
            //
            PRegionSize = ROUND_TO_PAGES(PRegionSize);
            EndingAddress = 0;
            StartingAddress = 0;

            //
            // Check if ZeroBits were specified
            //
            if (ZeroBits != 0)
            {
                //
                // Calculate the highest address and check if it's valid
                //
                HighestAddress = MAXULONG_PTR >> ZeroBits;
                if (HighestAddress > (ULONG_PTR)MM_HIGHEST_VAD_ADDRESS)
                {
                    Status = STATUS_INVALID_PARAMETER_3;
                    goto FailPathNoLock;
                }
            }
        }
        else
        {
            //
            // This is a reservation, so compute the starting address on the
            // expected 64KB granularity, and see where the ending address will
            // fall based on the aligned address and the passed in region size
            //
            EndingAddress = ((ULONG_PTR)PBaseAddress + PRegionSize - 1) | (PAGE_SIZE - 1);
            PRegionSize = EndingAddress + 1 - ROUND_DOWN((ULONG_PTR)PBaseAddress, _64K);
            StartingAddress = (ULONG_PTR)PBaseAddress;
        }

        // Charge quotas for the VAD
        Status = PsChargeProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Quota exceeded.\n");
            goto FailPathNoLock;
        }

        QuotaCharged = TRUE;

        //
        // Allocate and initialize the VAD
        //
        Vad = ExAllocatePoolWithTag(NonPagedPool, sizeof(MMVAD_LONG), 'SdaV');
        if (Vad == NULL)
        {
            DPRINT1("Failed to allocate a VAD!\n");
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto FailPathNoLock;
        }

        RtlZeroMemory(Vad, sizeof(MMVAD_LONG));
        if (AllocationType & MEM_COMMIT) Vad->u.VadFlags.MemCommit = 1;
        Vad->u.VadFlags.Protection = ProtectionMask;
        Vad->u.VadFlags.PrivateMemory = 1;
        if (AllocationType & MEM_ROTATE) Vad->u.VadFlags.VadType = VadRotatePhysical;
        if (AllocationType & MEM_RESERVE_PLACEHOLDER) Vad->u.VadFlags.Placeholder = 1;

        /* Long enough for MmSecureVirtualMemory to use u3 */
        Vad->u2.VadFlags2.LongVad = 1;
        Vad->ControlArea = NULL; // For Memory-Area hack

        //
        // Insert the VAD
        //
        Status = MiInsertVadEx(Vad,
                               &StartingAddress,
                               PRegionSize,
                               HighestAddress,
                               MM_VIRTMEM_GRANULARITY,
                               AllocationType);
        if (!NT_SUCCESS(Status))
        {
            /* A fixed address that is already in use fails on Windows too, callers retry elsewhere */
            if (Status == STATUS_CONFLICTING_ADDRESSES)
            {
                DPRINT("Failed to insert the VAD for %p, 0x%Ix bytes, type 0x%lx: 0x%lx\n",
                       (PVOID)StartingAddress, PRegionSize, AllocationType, Status);
            }
            else
            {
                DPRINT1("Failed to insert the VAD for %p, 0x%Ix bytes, type 0x%lx, highest %p: 0x%lx\n",
                        (PVOID)StartingAddress, PRegionSize, AllocationType, (PVOID)HighestAddress, Status);
            }
            ExFreePoolWithTag(Vad, 'SdaV');
            goto FailPathNoLock;
        }

        //
        // Detach and dereference the target process if
        // it was different from the current process
        //
        if (Attached) KeUnstackDetachProcess(&ApcState);
        if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);

        //
        // Use SEH to write back the base address and the region size. In the case
        // of an exception, we do not return back the exception code, as the memory
        // *has* been allocated. The caller would now have to call VirtualQuery
        // or do some other similar trick to actually find out where its memory
        // allocation ended up
        //
        _SEH2_TRY
        {
            *URegionSize = PRegionSize;
            *UBaseAddress = (PVOID)StartingAddress;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            //
            // Ignore exception!
            //
        }
        _SEH2_END;
        DPRINT("Reserved %x bytes at %p.\n", PRegionSize, StartingAddress);
        return STATUS_SUCCESS;
    }

    //
    // This is a MEM_COMMIT on top of an existing address which must have been
    // MEM_RESERVED already. Compute the start and ending base addresses based
    // on the user input, and then compute the actual region size once all the
    // alignments have been done.
    //
    EndingAddress = (((ULONG_PTR)PBaseAddress + PRegionSize - 1) | (PAGE_SIZE - 1));
    StartingAddress = (ULONG_PTR)PAGE_ALIGN(PBaseAddress);
    PRegionSize = EndingAddress - StartingAddress + 1;

    //
    // Lock the address space and make sure the process isn't already dead
    //
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);
    if (Process->VmDeleted)
    {
        DPRINT1("Process is dying\n");
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto FailPath;
    }

    //
    // Get the VAD for this address range, and make sure it exists
    //
    Result = MiCheckForConflictingNode(StartingAddress >> PAGE_SHIFT,
                                       EndingAddress >> PAGE_SHIFT,
                                       &Process->VadRoot,
                                       (PMMADDRESS_NODE*)&FoundVad);
    if (Result != TableFoundNode)
    {
        DPRINT1("Could not find a VAD for this allocation\n");
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    /* A placeholder only gets pages once something replaces it */
    if (FoundVad->u.VadFlags.Placeholder)
    {
        DPRINT1("Cannot commit pages of a placeholder\n");
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    if ((AllocationType & MEM_RESET) == MEM_RESET)
    {
        /// @todo HACK: pretend success
        DPRINT("MEM_RESET not supported\n");
        Status = STATUS_SUCCESS;
        goto FailPath;
    }

    /* MEM_RESET never discards anything, so the contents are always still there */
    if (AllocationType == MEM_RESET_UNDO)
    {
        Status = STATUS_SUCCESS;
        goto FailPath;
    }

    //
    // These kinds of VADs are illegal for this Windows function when trying to
    // commit an existing range
    //
    if ((FoundVad->u.VadFlags.VadType == VadAwe) ||
        (FoundVad->u.VadFlags.VadType == VadDevicePhysicalMemory) ||
        (FoundVad->u.VadFlags.VadType == VadLargePages))
    {
        DPRINT1("Illegal VAD for attempting a MEM_COMMIT\n");
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    //
    // Make sure that this address range actually fits within the VAD for it
    //
    if (((StartingAddress >> PAGE_SHIFT) < FoundVad->StartingVpn) ||
        ((EndingAddress >> PAGE_SHIFT) > FoundVad->EndingVpn))
    {
        DPRINT1("Address range does not fit into the VAD\n");
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto FailPath;
    }

    // Is this a previously reserved section being committed? If so, enter the
    // special section path
    //
    if (FoundVad->u.VadFlags.PrivateMemory == FALSE)
    {
        //
        // You cannot commit large page sections through this API
        //
        if (FoundVad->u.VadFlags.VadType == VadLargePageSection)
        {
            DPRINT1("Large page sections cannot be VirtualAlloc'd\n");
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPath;
        }

        //
        // You can only use caching flags on a rotate VAD
        //
        if ((Protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE)) &&
            (FoundVad->u.VadFlags.VadType != VadRotatePhysical))
        {
            DPRINT1("Cannot use caching flags with anything but rotate VADs\n");
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPath;
        }

        //
        // We should make sure that the section's permissions aren't being
        // messed with
        //
        if (FoundVad->u.VadFlags.NoChange)
        {
            //
            // Make sure it's okay to touch it
            // Note: The Windows 2003 kernel has a bug here, passing the
            // unaligned base address together with the aligned size,
            // potentially covering a region larger than the actual allocation.
            // Might be exposed through NtGdiCreateDIBSection w/ section handle
            // For now we keep this behavior.
            // TODO: analyze possible implications, create test case
            //
            Status = MiCheckSecuredVad(FoundVad,
                                       PBaseAddress,
                                       PRegionSize,
                                       ProtectionMask);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("Secured VAD being messed around with\n");
                goto FailPath;
            }
        }

        /* A view of a file is backed by the file already */
        if (FoundVad->ControlArea->FilePointer)
        {
            Status = STATUS_ALREADY_COMMITTED;
            goto FailPath;
        }

        /* The pages get the protection asked for, as long as the view allows it */
        CompatibleMask = MmCompatibleProtectionMask[FoundVad->u.VadFlags.Protection & MM_PROTECT_ACCESS] | PAGE_GUARD;
        if ((Protect | CompatibleMask) != CompatibleMask)
        {
            Status = STATUS_SECTION_PROTECTION;
            goto FailPath;
        }

        //
        // Rotate VADs cannot be guard pages or inaccessible, nor copy on write
        //
        if ((FoundVad->u.VadFlags.VadType == VadRotatePhysical) &&
            (Protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY | PAGE_NOACCESS | PAGE_GUARD)))
        {
            DPRINT1("Invalid page protection for rotate VAD\n");
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPath;
        }

        //
        // Compute the quota charge, then grab the commit lock
        //
        QuotaCharge = (ULONG)((EndingAddress >> PAGE_SHIFT) - (StartingAddress >> PAGE_SHIFT) + 1);

        /* The pages of this section live in a paging file */
        if (!MiChargeCommitment(QuotaCharge))
        {
            Status = STATUS_COMMITMENT_LIMIT;
            goto FailPath;
        }

        KeAcquireGuardedMutexUnsafe(&MmSectionCommitMutex);

        /* A large reserved section gives a chunk its prototype PTEs on the first commit there */
        Status = MiBuildViewProtoPtes(FoundVad, StartingAddress >> PAGE_SHIFT, EndingAddress >> PAGE_SHIFT);
        if (!NT_SUCCESS(Status))
        {
            KeReleaseGuardedMutexUnsafe(&MmSectionCommitMutex);
            MiReturnCommitment(QuotaCharge);
            goto FailPath;
        }

        //
        // Get the segment template PTE and start looping each page
        //
        TempPte = FoundVad->ControlArea->Segment->SegmentPteTemplate;
        ASSERT(TempPte.u.Long != 0);
        for (Vpn = StartingAddress >> PAGE_SHIFT; Vpn <= (EndingAddress >> PAGE_SHIFT); Vpn++)
        {
            //
            // For each non-already-committed page, write the invalid template PTE
            //
            PointerPte = MI_GET_PROTOTYPE_PTE_FOR_VPN(FoundVad, Vpn);
            ASSERT(PointerPte != NULL);
            if (PointerPte->u.Long == 0)
            {
                MI_WRITE_INVALID_PTE(PointerPte, TempPte);
            }
            else
            {
                QuotaFree++;
            }
        }

        //
        // Now do the commit accounting and release the lock
        //
        ASSERT(QuotaCharge >= QuotaFree);
        QuotaCharge -= QuotaFree;
        if (QuotaFree != 0) MiReturnCommitment(QuotaFree);
        FoundVad->ControlArea->Segment->NumberOfCommittedPages += QuotaCharge;
        KeReleaseGuardedMutexUnsafe(&MmSectionCommitMutex);

        //
        // We are done with committing the section pages
        //
        ChangeProtection = TRUE;
        Status = STATUS_SUCCESS;
        goto FailPath;
    }

    //
    // This is a specific ReactOS check because we only use normal and rotate VADs
    //
    ASSERT((FoundVad->u.VadFlags.VadType == VadNone) ||
           (FoundVad->u.VadFlags.VadType == VadRotatePhysical));

    //
    // Throw out attempts to use copy-on-write through this API path
    //
    if ((Protect & PAGE_WRITECOPY) || (Protect & PAGE_EXECUTE_WRITECOPY))
    {
        DPRINT1("Write copy attempted when not allowed\n");
        Status = STATUS_INVALID_PAGE_PROTECTION;
        goto FailPath;
    }

    /* Pages of a rotate view are readable or writable, and cached like the view */
    if (FoundVad->u.VadFlags.VadType == VadRotatePhysical)
    {
        Protect &= ~(PAGE_NOCACHE | PAGE_WRITECOMBINE);
        if (Protect & ~(PAGE_READONLY | PAGE_READWRITE))
        {
            DPRINT1("Invalid page protection for rotate VAD\n");
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPath;
        }

        switch (MiGetRotateViewCaching(FoundVad))
        {
            case MmWriteCombined:
                Protect |= PAGE_WRITECOMBINE;
                break;
            case MmNonCached:
                Protect |= PAGE_NOCACHE;
                break;
            default:
                break;
        }

        ProtectionMask = MiMakeProtectionMask(Protect);
        if (ProtectionMask == MM_INVALID_PROTECTION)
        {
            Status = STATUS_INVALID_PAGE_PROTECTION;
            goto FailPath;
        }
    }

    //
    // Initialize a demand-zero PTE
    //
    TempPte.u.Long = 0;
    TempPte.u.Soft.Protection = ProtectionMask;
    ASSERT(TempPte.u.Long != 0);

    //
    // Get the PTE, PDE and the last PTE for this address range
    //
    PointerPde = MiAddressToPde(StartingAddress);
    PointerPte = MiAddressToPte(StartingAddress);
    LastPte = MiAddressToPte(EndingAddress);

    //
    // Update the commit charge in the VAD as well as in the process, and check
    // if this commit charge was now higher than the last recorded peak, in which
    // case we also update the peak
    //
    if (!MiChargeCommitment(1 + LastPte - PointerPte))
    {
        Status = STATUS_COMMITMENT_LIMIT;
        goto FailPath;
    }

    FoundVad->u.VadFlags.CommitCharge += (1 + LastPte - PointerPte);
    Process->CommitCharge += (1 + LastPte - PointerPte);
    if (Process->CommitCharge > Process->CommitChargePeak)
    {
        Process->CommitChargePeak = Process->CommitCharge;
    }

    //
    // Lock the working set while we play with user pages and page tables
    //
    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);

    //
    // Make the current page table valid, and then loop each page within it
    //
    MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
    while (PointerPte <= LastPte)
    {
        //
        // Have we crossed into a new page table?
        //
        if (MiIsPteOnPdeBoundary(PointerPte))
        {
            //
            // Get the PDE and now make it valid too
            //
            PointerPde = MiPteToPde(PointerPte);
            MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
        }

        //
        // Is this a zero PTE as expected?
        //
        if (PointerPte->u.Long == 0)
        {
            //
            // First increment the count of pages in the page table for this
            // process
            //
            MiIncrementPageTableReferences(MiPteToAddress(PointerPte));

            //
            // And now write the invalid demand-zero PTE as requested
            //
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        }
        else if (PointerPte->u.Long == MmDecommittedPte.u.Long)
        {
            //
            // If the PTE was already decommitted, there is nothing else to do
            // but to write the new demand-zero PTE
            //
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        }
        else if (!(ChangeProtection) &&
                 (FoundVad->u.VadFlags.VadType != VadRotatePhysical) &&
                 (Protect != MiGetPageProtection(PointerPte)))
        {
            /* Private memory, possibly paged out, never a prototype PTE */
            ASSERT((PointerPte->u.Soft.Valid == 1) || (PointerPte->u.Soft.Prototype == 0));

            //
            // There's a change in protection, remember this for later, but do
            // not yet handle it.
            //
            ChangeProtection = TRUE;
        }

        //
        // Move to the next PTE
        //
        PointerPte++;
    }

    //
    // Release the working set lock, unlock the address space, and detach from
    // the target process if it was not the current process. Also dereference the
    // target process if this wasn't the case.
    //
    MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);
    Status = STATUS_SUCCESS;
FailPath:
    MmUnlockAddressSpace(AddressSpace);

    if (!NT_SUCCESS(Status))
    {
        if (Vad != NULL)
        {
            ExFreePoolWithTag(Vad, 'SdaV');
        }
    }

    //
    // Check if we need to update the protection
    //
    if (ChangeProtection)
    {
        PVOID ProtectBaseAddress = (PVOID)StartingAddress;
        SIZE_T ProtectSize = PRegionSize;
        ULONG OldProtection;

        //
        // Change the protection of the region
        //
        MiProtectVirtualMemory(Process,
                               &ProtectBaseAddress,
                               &ProtectSize,
                               Protect,
                               &OldProtection);
    }

FailPathNoLock:
    if (Attached) KeUnstackDetachProcess(&ApcState);
    if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);

    //
    // Only write back results on success
    //
    if (NT_SUCCESS(Status))
    {
        //
        // Use SEH to write back the base address and the region size. In the case
        // of an exception, we strangely do return back the exception code, even
        // though the memory *has* been allocated. This mimics Windows behavior and
        // there is not much we can do about it.
        //
        _SEH2_TRY
        {
            *URegionSize = PRegionSize;
            *UBaseAddress = (PVOID)StartingAddress;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else if (QuotaCharged)
    {
        PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
    }

    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtFreeVirtualMemory(IN HANDLE ProcessHandle,
                    IN PVOID* UBaseAddress,
                    IN PSIZE_T URegionSize,
                    IN ULONG FreeType)
{
    SIZE_T PRegionSize;
    PVOID PBaseAddress;
    LONG_PTR AlreadyDecommitted, CommitReduction = 0;
    LONG_PTR FirstCommit;
    ULONG_PTR StartingAddress, EndingAddress;
    PMMVAD Vad;
    PMMVAD NewVad;
    PMMVAD RotateVad = NULL;
    PVOID Rotate;
    NTSTATUS Status;
    PEPROCESS Process;
    PMMSUPPORT AddressSpace;
    PETHREAD CurrentThread = PsGetCurrentThread();
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;
    PAGED_CODE();

    //
    // Only two flags are supported, exclusively. A release may keep placeholders
    // in one of two ways instead.
    //
    if ((FreeType != MEM_RELEASE) &&
        (FreeType != MEM_DECOMMIT) &&
        (FreeType != (MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) &&
        (FreeType != (MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS)))
    {
        DPRINT1("Invalid FreeType (0x%08lx)\n", FreeType);
        return STATUS_INVALID_PARAMETER_4;
    }

    //
    // Enter SEH for probe and capture. On failure, return back to the caller
    // with an exception violation.
    //
    _SEH2_TRY
    {
        //
        // Check for user-mode parameters and make sure that they are writeable
        //
        if (PreviousMode != KernelMode)
        {
            ProbeForWritePointer(UBaseAddress);
            ProbeForWriteUlong(URegionSize);
        }

        //
        // Capture the current values
        //
        PBaseAddress = *UBaseAddress;
        PRegionSize = *URegionSize;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    //
    // Make sure the allocation isn't past the user area
    //
    if (PBaseAddress >= MM_HIGHEST_USER_ADDRESS)
    {
        DPRINT1("Virtual free base above User Space\n");
        return STATUS_INVALID_PARAMETER_2;
    }

    //
    // Make sure the allocation wouldn't overflow past the user area
    //
    if (((ULONG_PTR)MM_HIGHEST_USER_ADDRESS - (ULONG_PTR)PBaseAddress) < PRegionSize)
    {
        DPRINT1("Region size would overflow into kernel-memory\n");
        return STATUS_INVALID_PARAMETER_3;
    }

    /* Placeholders are split, merged or made again over a range the caller names */
    if ((FreeType & (MEM_PRESERVE_PLACEHOLDER | MEM_COALESCE_PLACEHOLDERS)) && !PRegionSize)
    {
        DPRINT1("Placeholder release without a size\n");
        return STATUS_INVALID_PARAMETER_3;
    }

    //
    // If this is for the current process, just use PsGetCurrentProcess
    //
    if (ProcessHandle == NtCurrentProcess())
    {
        Process = CurrentProcess;
    }
    else
    {
        //
        // Otherwise, reference the process with VM rights and attach to it if
        // this isn't the current process. We must attach because we'll be touching
        // PTEs and PDEs that belong to user-mode memory, and also touching the
        // Working Set which is stored in Hyperspace.
        //
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_VM_OPERATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;
        if (CurrentProcess != Process)
        {
            KeStackAttachProcess(&Process->Pcb, &ApcState);
            Attached = TRUE;
        }
    }

    DPRINT("NtFreeVirtualMemory: Process 0x%p, Address 0x%p, Size 0x%Ix, FreeType 0x%08lx\n",
           Process, PBaseAddress, PRegionSize, FreeType);

    //
    // Lock the address space
    //
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);

FindVad:
    RotateVad = NULL;

    //
    // If the address space is being deleted, fail the de-allocation since it's
    // too late to do anything about it
    //
    if (Process->VmDeleted)
    {
        DPRINT1("Process is dead\n");
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto FailPath;
    }

    //
    // Compute start and end addresses, and locate the VAD
    //
    StartingAddress = (ULONG_PTR)PAGE_ALIGN(PBaseAddress);
    EndingAddress = ((ULONG_PTR)PBaseAddress + PRegionSize - 1) | (PAGE_SIZE - 1);
    Vad = MiLocateAddress((PVOID)StartingAddress);
    if (!Vad)
    {
        DPRINT1("Unable to find VAD for address 0x%p\n", StartingAddress);
        Status = STATUS_MEMORY_NOT_ALLOCATED;
        goto FailPath;
    }

    /* The address space stays reserved, only the VADs describing it change */
    if (FreeType != MEM_RELEASE && FreeType != MEM_DECOMMIT)
    {
        Status = MiReleaseKeepingPlaceholders(Process,
                                              Vad,
                                              StartingAddress,
                                              EndingAddress,
                                              FreeType,
                                              &CommitReduction);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Placeholder release 0x%lx of %p to %p failed 0x%lx\n",
                    FreeType, (PVOID)StartingAddress, (PVOID)EndingAddress, Status);
            goto FailPath;
        }

        Vad = NULL;
        goto Done;
    }

    /* A view being rotated by another thread can only go once that is done */
    if (Vad->u.VadFlags.VadType == VadRotatePhysical)
    {
        Rotate = MiReferenceRotatingRange(Process, (PVOID)StartingAddress);
        if (Rotate != NULL)
        {
            MmUnlockAddressSpace(AddressSpace);
            MiWaitForRotatingRange(Rotate);
            MmLockAddressSpace(AddressSpace);
            goto FindVad;
        }

        RotateVad = Vad;
    }

    //
    // If the range exceeds the VAD's ending VPN, fail this request
    //
    if (Vad->EndingVpn < (EndingAddress >> PAGE_SHIFT))
    {
        DPRINT1("Address 0x%p is beyond the VAD\n", EndingAddress);
        Status = STATUS_UNABLE_TO_FREE_VM;
        goto FailPath;
    }

    //
    // Only private memory (except rotate VADs) can be freed through here */
    //
    if ((!(Vad->u.VadFlags.PrivateMemory) &&
         (Vad->u.VadFlags.VadType != VadRotatePhysical)) ||
        (Vad->u.VadFlags.VadType == VadDevicePhysicalMemory))
    {
        DPRINT("Attempt to free section memory\n");
        Status = STATUS_UNABLE_TO_DELETE_SECTION;
        goto FailPath;
    }

    //
    // Don't allow freeing of protected VADs (PEB/TEB/shared user page)
    //
    if (Vad->u.VadFlags.NoChange != 0)
    {
        DPRINT1("Attempt to free protected VAD\n");
        Status = STATUS_INVALID_PAGE_PROTECTION;
        goto FailPath;
    }

    //
    //  Now we can try the operation. First check if this is a RELEASE or a DECOMMIT
    //
    if (FreeType & MEM_RELEASE)
    {
        //
        // ARM3 only supports these VADs in this path
        //
        ASSERT((Vad->u.VadFlags.VadType == VadNone) ||
               (Vad->u.VadFlags.VadType == VadRotatePhysical));

        //
        // Is the caller trying to remove the whole VAD, or remove only a portion
        // of it? If no region size is specified, then the assumption is that the
        // whole VAD is to be destroyed
        //
        if (!PRegionSize)
        {
            //
            // The caller must specify the base address identically to the range
            // that is stored in the VAD.
            //
            if (((ULONG_PTR)PBaseAddress >> PAGE_SHIFT) != Vad->StartingVpn)
            {
                DPRINT1("Address 0x%p does not match the VAD\n", PBaseAddress);
                Status = STATUS_FREE_VM_NOT_AT_BASE;
                goto FailPath;
            }

            //
            // Now compute the actual start/end addresses based on the VAD
            //
            StartingAddress = Vad->StartingVpn << PAGE_SHIFT;
            EndingAddress = (Vad->EndingVpn << PAGE_SHIFT) | (PAGE_SIZE - 1);

            //
            // Finally lock the working set and remove the VAD from the VAD tree
            //
            MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
            ASSERT(Process->VadRoot.NumberGenericTableElements >= 1);
            MiRemoveNode((PMMADDRESS_NODE)Vad, &Process->VadRoot);
            PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
        }
        else
        {
            //
            // This means the caller wants to release a specific region within
            // the range. We have to find out which range this is -- the following
            // possibilities exist plus their union (CASE D):
            //
            // STARTING ADDRESS                                   ENDING ADDRESS
            // [<========][========================================][=========>]
            //   CASE A                  CASE B                       CASE C
            //
            //
            // First, check for case A or D
            //
            if ((StartingAddress >> PAGE_SHIFT) == Vad->StartingVpn)
            {
                //
                // Check for case D
                //
                if ((EndingAddress >> PAGE_SHIFT) == Vad->EndingVpn)
                {
                    //
                    // Case D (freeing the entire region)
                    //
                    // This is the easiest one to handle -- it is identical to
                    // the code path above when the caller sets a zero region size
                    // and the whole VAD is destroyed
                    //
                    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
                    ASSERT(Process->VadRoot.NumberGenericTableElements >= 1);
                    MiRemoveNode((PMMADDRESS_NODE)Vad, &Process->VadRoot);
                    PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
                }
                else
                {
                    //
                    // Case A (freeing a part at the beginning)
                    //
                    // This case is pretty easy too -- we compute a bunch of
                    // pages to decommit, and then push the VAD's starting address
                    // a bit further down, then decrement the commit charge
                    //
                    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
                    CommitReduction = MiCalculatePageCommitment(StartingAddress,
                                                                EndingAddress,
                                                                Vad,
                                                                Process);
                    Vad->u.VadFlags.CommitCharge -= CommitReduction;
                    Vad->StartingVpn = (EndingAddress + 1) >> PAGE_SHIFT;

                    //
                    // After analyzing the VAD, set it to NULL so that we don't
                    // free it in the exit path
                    //
                    Vad = NULL;
                }
            }
            else
            {
                //
                // This is case B or case C. First check for case C
                //
                if ((EndingAddress >> PAGE_SHIFT) == Vad->EndingVpn)
                {
                    //
                    // Case C (freeing a part at the end)
                    //
                    // This is pretty easy and similar to case A. We compute the
                    // amount of pages to decommit, update the VAD's commit charge
                    // and then change the ending address of the VAD to be a bit
                    // smaller.
                    //
                    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
                    CommitReduction = MiCalculatePageCommitment(StartingAddress,
                                                                EndingAddress,
                                                                Vad,
                                                                Process);
                    Vad->u.VadFlags.CommitCharge -= CommitReduction;
                    Vad->EndingVpn = (StartingAddress - 1) >> PAGE_SHIFT;
                }
                else
                {
                    //
                    // Case B (freeing a part in the middle)
                    //
                    // This is the hardest one. Because we are removing a chunk
                    // of memory from the very middle of the VAD, we must actually
                    // split the VAD into two new VADs and compute the commit
                    // charges for each of them, and reinsert new charges.
                    //
                    NewVad = ExAllocatePoolZero(NonPagedPool, sizeof(MMVAD_LONG), 'SdaV');
                    if (NewVad == NULL)
                    {
                        DPRINT1("Failed to allocate a VAD!\n");
                        Status = STATUS_INSUFFICIENT_RESOURCES;
                        goto FailPath;
                    }

                    // Charge quota for the new VAD
                    Status = PsChargeProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));

                    if (!NT_SUCCESS(Status))
                    {
                        DPRINT1("Ran out of process quota whilst creating new VAD!\n");
                        ExFreePoolWithTag(NewVad, 'SdaV');
                        Status = STATUS_QUOTA_EXCEEDED;
                        goto FailPath;
                    }

                    //
                    // This new VAD describes the second chunk, so we keep the end
                    // address of the original and adjust the start to point past
                    // the released region.
                    // The commit charge will be calculated below.
                    //
                    NewVad->StartingVpn = (EndingAddress + 1) >> PAGE_SHIFT;
                    NewVad->EndingVpn = Vad->EndingVpn;
                    NewVad->u.LongFlags = Vad->u.LongFlags;
                    NewVad->u.VadFlags.CommitCharge = 0;
                    NewVad->u2.VadFlags2.LongVad = 1;
                    ASSERT(NewVad->EndingVpn >= NewVad->StartingVpn);

                    //
                    // Get the commit charge for the released region
                    //
                    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);
                    CommitReduction = MiCalculatePageCommitment(StartingAddress,
                                                                EndingAddress,
                                                                Vad,
                                                                Process);

                    //
                    // Adjust the end of the original VAD (first chunk).
                    //
                    Vad->EndingVpn = (StartingAddress - 1) >> PAGE_SHIFT;

                    //
                    // Now the addresses for both VADs are consistent,
                    // so insert the new one.
                    //
                    MiInsertVad(NewVad, &Process->VadRoot);

                    //
                    // Calculate the commit charge for the first split.
                    // The second chunk's size is the original size, minus the
                    // released region's size, minus this first chunk.
                    //
                    FirstCommit = MiCalculatePageCommitment(Vad->StartingVpn << PAGE_SHIFT,
                                                            StartingAddress - 1,
                                                            Vad,
                                                            Process);
                    NewVad->u.VadFlags.CommitCharge = Vad->u.VadFlags.CommitCharge - CommitReduction - FirstCommit;
                    Vad->u.VadFlags.CommitCharge = FirstCommit;
                }

                //
                // After analyzing the VAD, set it to NULL so that we don't
                // free it in the exit path
                //
                Vad = NULL;
            }
        }

        //
        // Now we have a range of pages to dereference, so call the right API
        // to do that and then release the working set, since we're done messing
        // around with process pages.
        //
        MiDeleteVirtualAddresses(StartingAddress, EndingAddress, RotateVad);
        MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);
    }
    else
    {
        //
        // This is the decommit path. You cannot decommit from the following VADs in
        // Windows, so fail the call. Rotate views can be decommitted.
        //
        if ((Vad->u.VadFlags.VadType == VadAwe) ||
            (Vad->u.VadFlags.VadType == VadLargePages))
        {
            DPRINT1("Trying to decommit from invalid VAD: %s at %p, VAD type %lu\n",
                    Process->ImageFileName, PBaseAddress, (ULONG)Vad->u.VadFlags.VadType);
            Status = STATUS_MEMORY_NOT_ALLOCATED;
            goto FailPath;
        }

        /* A placeholder has no pages, and its PTEs have to stay empty for whatever replaces it */
        if (Vad->u.VadFlags.Placeholder)
        {
            DPRINT1("Trying to decommit a placeholder at %p\n", PBaseAddress);
            Status = STATUS_CONFLICTING_ADDRESSES;
            goto FailPath;
        }

        //
        // If the caller did not specify a region size, first make sure that this
        // region is actually committed. If it is, then compute the ending address
        // based on the VAD.
        //
        if (!PRegionSize)
        {
            if (((ULONG_PTR)PBaseAddress >> PAGE_SHIFT) != Vad->StartingVpn)
            {
                DPRINT1("Decomitting non-committed memory\n");
                Status = STATUS_FREE_VM_NOT_AT_BASE;
                goto FailPath;
            }
            EndingAddress = (Vad->EndingVpn << PAGE_SHIFT) | (PAGE_SIZE - 1);
        }

        //
        // Decommit the PTEs for the range plus the actual backing pages for the
        // range, then reduce that amount from the commit charge in the VAD
        //
        AlreadyDecommitted = MiDecommitPages((PVOID)StartingAddress,
                                             MiAddressToPte(EndingAddress),
                                             Process,
                                             Vad);
        CommitReduction = MiAddressToPte(EndingAddress) -
                          MiAddressToPte(StartingAddress) +
                          1 -
                          AlreadyDecommitted;

        ASSERT(CommitReduction >= 0);
        ASSERT(Vad->u.VadFlags.CommitCharge >= CommitReduction);
        Vad->u.VadFlags.CommitCharge -= CommitReduction;

        //
        // We are done, go to the exit path without freeing the VAD as it remains
        // valid since we have not released the allocation.
        //
        Vad = NULL;
    }

Done:
    Status = STATUS_SUCCESS;

    //
    // Update the process counters
    //
    PRegionSize = EndingAddress - StartingAddress + 1;
    Process->CommitCharge -= CommitReduction;
    if (CommitReduction != 0) MiReturnCommitment(CommitReduction);
    if (FreeType == MEM_RELEASE) Process->VirtualSize -= PRegionSize;

    //
    // Unlock the address space and free the VAD in failure cases. Next,
    // detach from the target process so we can write the region size and the
    // base address to the correct source process, and dereference the target
    // process.
    //
    MmUnlockAddressSpace(AddressSpace);
    if (Vad)
    {
        MiFreeSecuredRanges(Vad);

        if (Vad->u.VadFlags.CommitCharge != 0)
        {
            MiReturnCommitment(Vad->u.VadFlags.CommitCharge);
            Process->CommitCharge -= Vad->u.VadFlags.CommitCharge;
        }

        ExFreePool(Vad);
    }
    if (Attached) KeUnstackDetachProcess(&ApcState);
    if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);

    //
    // Use SEH to safely return the region size and the base address of the
    // deallocation. If we get an access violation, don't return a failure code
    // as the deallocation *has* happened. The caller will just have to figure
    // out another way to find out where it is (such as VirtualQuery).
    //
    _SEH2_TRY
    {
        *URegionSize = PRegionSize;
        *UBaseAddress = (PVOID)StartingAddress;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    _SEH2_END;
    return Status;

    //
    // In the failure path, we detach and dereference the target process, and
    // return whatever failure code was sent.
    //
FailPath:
    MmUnlockAddressSpace(AddressSpace);
    if (Attached) KeUnstackDetachProcess(&ApcState);
    if (ProcessHandle != NtCurrentProcess()) ObDereferenceObject(Process);
    return Status;
}


PHYSICAL_ADDRESS
NTAPI
MmGetPhysicalAddress(PVOID Address)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    MMPDE TempPde;
    MMPTE TempPte;

    /* Check if the PXE/PPE/PDE is valid */
    if (
#if (_MI_PAGING_LEVELS == 4)
        (MiAddressToPxe(Address)->u.Hard.Valid) &&
#endif
#if (_MI_PAGING_LEVELS >= 3)
        (MiAddressToPpe(Address)->u.Hard.Valid) &&
#endif
        (MiAddressToPde(Address)->u.Hard.Valid))
    {
        /* Check for large pages */
        TempPde = *MiAddressToPde(Address);
        if (MI_IS_PAGE_LARGE(&TempPde))
        {
            /* Physical address is base page + large page offset */
            PhysicalAddress.QuadPart = (ULONG64)TempPde.u.Hard.PageFrameNumber << PAGE_SHIFT;
            PhysicalAddress.QuadPart += ((ULONG_PTR)Address & (PAGE_SIZE * PTE_PER_PAGE - 1));
            return PhysicalAddress;
        }

        /* Check if the PTE is valid */
        TempPte = *MiAddressToPte(Address);
        if (TempPte.u.Hard.Valid)
        {
            /* Physical address is base page + page offset */
            PhysicalAddress.QuadPart = (ULONG64)TempPte.u.Hard.PageFrameNumber << PAGE_SHIFT;
            PhysicalAddress.QuadPart += ((ULONG_PTR)Address & (PAGE_SIZE - 1));
            return PhysicalAddress;
        }
    }

    KeRosDumpStackFrames(NULL, 20);
    DPRINT1("MM:MmGetPhysicalAddressFailed base address was %p\n", Address);
    PhysicalAddress.QuadPart = 0;
    return PhysicalAddress;
}


/* EOF */
