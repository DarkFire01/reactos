/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/mm/ARM3/section.c
 * PURPOSE:         ARM Memory Manager Section Support
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/* The low bits of the section attributes name a preferred NUMA node, counted from 1 */
#define MI_SECTION_NODE_MASK    0x7F

#ifndef SEC_PARTITION_OWNER_HANDLE
#define SEC_PARTITION_OWNER_HANDLE  0x00040000
#endif

/* GLOBALS ********************************************************************/

ACCESS_MASK MmMakeSectionAccess[8] =
{
    SECTION_MAP_READ,
    SECTION_MAP_READ,
    SECTION_MAP_EXECUTE,
    SECTION_MAP_EXECUTE | SECTION_MAP_READ,
    SECTION_MAP_WRITE,
    SECTION_MAP_READ,
    SECTION_MAP_EXECUTE | SECTION_MAP_WRITE,
    SECTION_MAP_EXECUTE | SECTION_MAP_READ
};

ACCESS_MASK MmMakeFileAccess[8] =
{
    FILE_READ_DATA,
    FILE_READ_DATA,
    FILE_EXECUTE,
    FILE_EXECUTE | FILE_READ_DATA,
    FILE_WRITE_DATA | FILE_READ_DATA,
    FILE_READ_DATA,
    FILE_EXECUTE | FILE_WRITE_DATA | FILE_READ_DATA,
    FILE_EXECUTE | FILE_READ_DATA
};

CHAR MmUserProtectionToMask1[16] =
{
    0,
    MM_NOACCESS,
    MM_READONLY,
    (CHAR)MM_INVALID_PROTECTION,
    MM_READWRITE,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    MM_WRITECOPY,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION
};

CHAR MmUserProtectionToMask2[16] =
{
    0,
    MM_EXECUTE,
    MM_EXECUTE_READ,
    (CHAR)MM_INVALID_PROTECTION,
    MM_EXECUTE_READWRITE,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    MM_EXECUTE_WRITECOPY,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION,
    (CHAR)MM_INVALID_PROTECTION
};

ULONG MmCompatibleProtectionMask[8] =
{
    PAGE_NOACCESS,

    PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY,

    PAGE_NOACCESS | PAGE_EXECUTE,

    PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE |
    PAGE_EXECUTE_READ | PAGE_EXECUTE_WRITECOPY,

    PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY | PAGE_READWRITE,

    PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY,

    PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY | PAGE_READWRITE |
    PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
    PAGE_EXECUTE_WRITECOPY,

    PAGE_NOACCESS | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE |
    PAGE_EXECUTE_READ | PAGE_EXECUTE_WRITECOPY
};

MMSESSION MmSession;
KGUARDED_MUTEX MmSectionCommitMutex;
MM_AVL_TABLE MmSectionBasedRoot;
KGUARDED_MUTEX MmSectionBasedMutex;
PVOID MmHighSectionBase;

POBJECT_TYPE MmSectionObjectType;
ULONG_PTR MmSubsectionBase;

static GENERIC_MAPPING MiSectionMapping =
{
    STANDARD_RIGHTS_READ | SECTION_MAP_READ | SECTION_QUERY,
    STANDARD_RIGHTS_WRITE | SECTION_MAP_WRITE,
    STANDARD_RIGHTS_EXECUTE | SECTION_MAP_EXECUTE,
    SECTION_ALL_ACCESS
};

/* Pages covered by one chunk of prototype PTEs in a reserved paging file section */
#define MI_PAGEFILE_CHUNK_PTES      ((ULONG)(_1MB / sizeof(MMPTE)))

#define TAG_PAGEFILE_PROTOTYPES     'pSmM'

/* PRIVATE FUNCTIONS **********************************************************/

/**
 * @brief Tells whether a paging file section gets its prototype PTEs one chunk at a time.
 */
static
BOOLEAN
MiIsChunkedPagefileMap(
    _In_ PCONTROL_AREA ControlArea)
{
    return (BOOLEAN)((ControlArea->FilePointer == NULL) &&
                     (((PSUBSECTION)(ControlArea + 1))->NextSubsection != NULL));
}

/**
 * @brief Finds the subsection of a paging file section that holds a page.
 * @remarks Subsections follow the control area back to back and all but the last are full.
 */
static
PSUBSECTION
MiGetPagefileSubsection(
    _In_ PCONTROL_AREA ControlArea,
    _In_ ULONG64 PageIndex)
{
    PSUBSECTION Subsection = (PSUBSECTION)(ControlArea + 1);

    ASSERT(ControlArea->FilePointer == NULL);

    /* Only nonpaged structures are read, callers may hold the PFN lock */
    Subsection += PageIndex / Subsection->PtesInSubsection;
    ASSERT((PageIndex - Subsection->StartingSector) < Subsection->PtesInSubsection);

    return Subsection;
}

/**
 * @brief Gets the prototype PTE of a page in a paging file section.
 *
 * @param[in] ControlArea
 * Control area of a section without a file.
 *
 * @param[in] PageIndex
 * Page inside the segment.
 *
 * @return The prototype PTE, or NULL when nothing was ever committed in its chunk.
 */
PMMPTE
NTAPI
MiGetPagefileProtoPte(
    _In_ PCONTROL_AREA ControlArea,
    _In_ ULONG64 PageIndex)
{
    PSUBSECTION Subsection;
    PMMPTE Base;

    Subsection = MiGetPagefileSubsection(ControlArea, PageIndex);
    Base = *(PMMPTE volatile *)&Subsection->SubsectionBase;
    if (!Base)
        return NULL;

    return &Base[PageIndex - Subsection->StartingSector];
}

/**
 * @brief Gives the chunks covering a range of a paging file section their prototype PTEs.
 *
 * @param[in] ControlArea
 * Control area of a section without a file.
 *
 * @param[in] FirstPage
 * First page of the range.
 *
 * @param[in] PageCount
 * Number of pages, all inside the segment.
 *
 * @return STATUS_INSUFFICIENT_RESOURCES if paged pool ran out.
 *
 * @remarks MmSectionCommitMutex must be held. A chunk stays until the segment is deleted.
 */
NTSTATUS
NTAPI
MiBuildPagefileProtoPtes(
    _In_ PCONTROL_AREA ControlArea,
    _In_ ULONG64 FirstPage,
    _In_ ULONG64 PageCount)
{
    PSUBSECTION Subsection, LastSubsection;
    SIZE_T Bytes;
    PMMPTE Base;
    KIRQL OldIrql;

    ASSERT(PageCount != 0);
    ASSERT(PageCount <= (ControlArea->Segment->TotalNumberOfPtes - FirstPage));

    Subsection = MiGetPagefileSubsection(ControlArea, FirstPage);
    LastSubsection = MiGetPagefileSubsection(ControlArea, FirstPage + PageCount - 1);

    for (; Subsection <= LastSubsection; Subsection++)
    {
        if (Subsection->SubsectionBase)
            continue;

        Bytes = (SIZE_T)Subsection->PtesInSubsection * sizeof(MMPTE);
        Base = ExAllocatePoolWithTag(PagedPool, Bytes, TAG_PAGEFILE_PROTOTYPES);
        if (!Base)
            return STATUS_INSUFFICIENT_RESOURCES;

        /* Every page of a new chunk is reserved */
        RtlZeroMemory(Base, Bytes);

        /* Faults look the chunk up holding only the PFN lock or the working set lock */
        OldIrql = MiAcquirePfnLock();
        Subsection->SubsectionBase = Base;
        MiReleasePfnLock(OldIrql);
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Gives the pages a view of a paging file section commits their prototype PTEs.
 *
 * @param[in] Vad
 * View of a section without a file.
 *
 * @param[in] StartingVpn
 * First virtual page of the range.
 *
 * @param[in] EndingVpn
 * Last virtual page of the range.
 *
 * @remarks MmSectionCommitMutex must be held.
 */
NTSTATUS
NTAPI
MiBuildViewProtoPtes(
    _In_ PMMVAD Vad,
    _In_ ULONG_PTR StartingVpn,
    _In_ ULONG_PTR EndingVpn)
{
    ULONG64 FirstPage;

    ASSERT((StartingVpn >= Vad->StartingVpn) && (EndingVpn <= Vad->EndingVpn));

    if (!MiIsChunkedPagefileMap(Vad->ControlArea))
        return STATUS_SUCCESS;

    /* The chunk the view starts in was built when it was mapped */
    if ((Vad->FirstPrototypePte + (EndingVpn - Vad->StartingVpn)) <= Vad->LastContiguousPte)
        return STATUS_SUCCESS;

    FirstPage = (((ULONG64)Vad->u2.VadFlags2.FileOffset << 16) >> PAGE_SHIFT) +
                (StartingVpn - Vad->StartingVpn);

    return MiBuildPagefileProtoPtes(Vad->ControlArea, FirstPage, EndingVpn - StartingVpn + 1);
}

static
BOOLEAN
MiIsProtectionCompatible(IN ULONG SectionPageProtection,
                         IN ULONG NewSectionPageProtection)
{
    ULONG ProtectionMask, CompatibleMask;

    /* Calculate the protection mask and make sure it's valid */
    ProtectionMask = MiMakeProtectionMask(SectionPageProtection);
    if (ProtectionMask == MM_INVALID_PROTECTION)
    {
        DPRINT1("Invalid protection mask\n");
        return FALSE;
    }

    /* Calculate the compatible mask */
    CompatibleMask = MmCompatibleProtectionMask[ProtectionMask & 0x7] |
                     PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE;

    /* See if the mapping protection is compatible with the create protection */
    return ((CompatibleMask | NewSectionPageProtection) == CompatibleMask);
}

ULONG
NTAPI
MiMakeProtectionMask(IN ULONG Protect)
{
    ULONG Mask1, Mask2, ProtectMask;

    /* PAGE_EXECUTE_WRITECOMBINE is theoretically the maximum */
    if (Protect >= (PAGE_WRITECOMBINE * 2)) return MM_INVALID_PROTECTION;

    /*
     * Windows API protection mask can be understood as two bitfields, differing
     * by whether or not execute rights are being requested
     */
    Mask1 = Protect & 0xF;
    Mask2 = (Protect >> 4) & 0xF;

    /* Check which field is there */
    if (!Mask1)
    {
        /* Mask2 must be there, use it to determine the PTE protection */
        if (!Mask2) return MM_INVALID_PROTECTION;
        ProtectMask = MmUserProtectionToMask2[Mask2];
    }
    else
    {
        /* Mask2 should not be there, use Mask1 to determine the PTE mask */
        if (Mask2) return MM_INVALID_PROTECTION;
        ProtectMask = MmUserProtectionToMask1[Mask1];
    }

    /* Make sure the final mask is a valid one */
    if (ProtectMask == MM_INVALID_PROTECTION) return MM_INVALID_PROTECTION;

    /* Check for PAGE_GUARD option */
    if (Protect & PAGE_GUARD)
    {
        /* It's not valid on no-access, nocache, or writecombine pages */
        if ((ProtectMask == MM_NOACCESS) ||
            (Protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE)))
        {
            /* Fail such requests */
            return MM_INVALID_PROTECTION;
        }

        /* This actually turns on guard page in this scenario! */
        ProtectMask |= MM_GUARDPAGE;
    }

    /* Check for nocache option */
    if (Protect & PAGE_NOCACHE)
    {
        /* The earlier check should've eliminated this possibility */
        ASSERT((Protect & PAGE_GUARD) == 0);

        /* Check for no-access page or write combine page */
        if ((ProtectMask == MM_NOACCESS) || (Protect & PAGE_WRITECOMBINE))
        {
            /* Such a request is invalid */
            return MM_INVALID_PROTECTION;
        }

        /* Add the PTE flag */
        ProtectMask |= MM_NOCACHE;
    }

    /* Check for write combine option */
    if (Protect & PAGE_WRITECOMBINE)
    {
        /* The two earlier scenarios should've caught this */
        ASSERT((Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0);

        /* Don't allow on no-access pages */
        if (ProtectMask == MM_NOACCESS) return MM_INVALID_PROTECTION;

        /* Select write-combining, or safely fall back if PAT is unavailable. */
#if defined(_M_IX86)
        if (KeFeatureBits & KF_PAT)
            ProtectMask |= MM_WRITECOMBINE;
        else
            ProtectMask |= MM_NOCACHE;
#else
        ProtectMask |= MM_WRITECOMBINE;
#endif
    }

    /* Return the final MM PTE protection mask */
    return ProtectMask;
}

BOOLEAN
NTAPI
MiInitializeSystemSpaceMap(IN PMMSESSION InputSession OPTIONAL)
{
    SIZE_T AllocSize, BitmapSize, Size;
    PVOID ViewStart;
    PMMSESSION Session;

    /* Check if this a session or system space */
    if (InputSession)
    {
        /* Use the input session */
        Session = InputSession;
        ViewStart = MiSessionViewStart;
        Size = MmSessionViewSize;
    }
    else
    {
        /* Use the system space "session" */
        Session = &MmSession;
        ViewStart = MiSystemViewStart;
        Size = MmSystemViewSize;
    }

    /* Initialize the system space lock */
    Session->SystemSpaceViewLockPointer = &Session->SystemSpaceViewLock;
    KeInitializeGuardedMutex(Session->SystemSpaceViewLockPointer);

    /* Set the start address */
    Session->SystemSpaceViewStart = ViewStart;

    /* Create a bitmap to describe system space */
    BitmapSize = sizeof(RTL_BITMAP) + ((((Size / MI_SYSTEM_VIEW_BUCKET_SIZE) + 31) / 32) * sizeof(ULONG));
    Session->SystemSpaceBitMap = ExAllocatePoolWithTag(NonPagedPool,
                                                       BitmapSize,
                                                       TAG_MM);
    ASSERT(Session->SystemSpaceBitMap);
    RtlInitializeBitMap(Session->SystemSpaceBitMap,
                        (PULONG)(Session->SystemSpaceBitMap + 1),
                        (ULONG)(Size / MI_SYSTEM_VIEW_BUCKET_SIZE));

    /* Set system space fully empty to begin with */
    RtlClearAllBits(Session->SystemSpaceBitMap);

    /* Set default hash flags */
    Session->SystemSpaceHashSize = 31;
    Session->SystemSpaceHashKey = Session->SystemSpaceHashSize - 1;
    Session->SystemSpaceHashEntries = 0;

    /* Calculate how much space for the hash views we'll need */
    AllocSize = sizeof(MMVIEW) * Session->SystemSpaceHashSize;
    ASSERT(AllocSize < PAGE_SIZE);

    /* Allocate and zero the view table */
    Session->SystemSpaceViewTable = ExAllocatePoolWithTag(Session == &MmSession ?
                                                          NonPagedPool :
                                                          PagedPool,
                                                          AllocSize,
                                                          TAG_MM);
    ASSERT(Session->SystemSpaceViewTable != NULL);
    RtlZeroMemory(Session->SystemSpaceViewTable, AllocSize);

    /* Success */
    return TRUE;
}

static
PVOID
MiInsertInSystemSpace(IN PMMSESSION Session,
                      IN ULONG Buckets,
                      IN PCONTROL_AREA ControlArea,
                      IN ULONG_PTR StartingPage,
                      IN BOOLEAN UserReference,
                      IN BOOLEAN ReadOnly)
{
    PVOID Base;
    ULONG Hash, i, HashSize;
    ULONG_PTR Entry;
    PMMVIEW OldTable;
    PAGED_CODE();

    /* Stay within 4GB */
    ASSERT(Buckets < MI_SYSTEM_VIEW_BUCKET_SIZE);

    /* Lock system space */
    KeAcquireGuardedMutex(Session->SystemSpaceViewLockPointer);

    /* Check if we're going to exhaust hash entries */
    if ((Session->SystemSpaceHashEntries + 8) > Session->SystemSpaceHashSize)
    {
        /* Double the hash size */
        HashSize = Session->SystemSpaceHashSize * 2;

        /* Save the old table and allocate a new one */
        OldTable = Session->SystemSpaceViewTable;
        Session->SystemSpaceViewTable = ExAllocatePoolWithTag(Session ==
                                                              &MmSession ?
                                                              NonPagedPool :
                                                              PagedPool,
                                                              HashSize *
                                                              sizeof(MMVIEW),
                                                              TAG_MM);
        if (!Session->SystemSpaceViewTable)
        {
            /* Failed to allocate a new table, keep the old one for now */
            Session->SystemSpaceViewTable = OldTable;
        }
        else
        {
            /* Clear the new table and set the new ahsh and key */
            RtlZeroMemory(Session->SystemSpaceViewTable, HashSize * sizeof(MMVIEW));
            Session->SystemSpaceHashSize = HashSize;
            Session->SystemSpaceHashKey = Session->SystemSpaceHashSize - 1;

            /* Loop the old table */
            for (i = 0; i < Session->SystemSpaceHashSize / 2; i++)
            {
                /* Check if the entry was valid */
                if (OldTable[i].Entry)
                {
                    /* Re-hash the old entry and search for space in the new table */
                    Hash = (OldTable[i].Entry >> 16) % Session->SystemSpaceHashKey;
                    while (Session->SystemSpaceViewTable[Hash].Entry)
                    {
                        /* Loop back at the beginning if we had an overflow */
                        if (++Hash >= Session->SystemSpaceHashSize) Hash = 0;
                    }

                    /* Write the old entry in the new table */
                    Session->SystemSpaceViewTable[Hash] = OldTable[i];
                }
            }

            /* Free the old table */
            ExFreePool(OldTable);
        }
    }

    /* Check if we ran out */
    if (Session->SystemSpaceHashEntries == Session->SystemSpaceHashSize)
    {
        DPRINT1("Ran out of system view hash entries\n");
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return NULL;
    }

    /* Find space where to map this view */
    i = RtlFindClearBitsAndSet(Session->SystemSpaceBitMap, Buckets, 0);
    if (i == 0xFFFFFFFF)
    {
        /* Out of space, fail */
        Session->BitmapFailures++;
        DPRINT("Out of system view space\n");
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return NULL;
    }

    /* Compute the base address */
    Base = (PVOID)((ULONG_PTR)Session->SystemSpaceViewStart + (i * MI_SYSTEM_VIEW_BUCKET_SIZE));
    NT_ASSERT(((ULONG_PTR)Base & (MI_SYSTEM_VIEW_BUCKET_SIZE - 1)) == 0);

    /* Get the hash entry for this allocation */
    Entry = (ULONG_PTR)Base + Buckets;
    Hash = (Entry >> 16) % Session->SystemSpaceHashKey;

    /* Loop hash entries until a free one is found */
    while (Session->SystemSpaceViewTable[Hash].Entry)
    {
        /* Unless we overflow, in which case loop back at hash o */
        if (++Hash >= Session->SystemSpaceHashSize) Hash = 0;
    }

    /* Add this entry into the hash table */
    Session->SystemSpaceViewTable[Hash].Entry = Entry;
    Session->SystemSpaceViewTable[Hash].ControlArea = ControlArea;
    Session->SystemSpaceViewTable[Hash].StartingPage = StartingPage;
    Session->SystemSpaceViewTable[Hash].FilledPages = 0;
    Session->SystemSpaceViewTable[Hash].UserReference = UserReference;
    Session->SystemSpaceViewTable[Hash].ReadOnly = ReadOnly;

    /* Hash entry found, increment total and return the base address */
    Session->SystemSpaceHashEntries++;
    KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
    return Base;
}

/**
 * @brief Finds the entry of a system view.
 * @remarks The system space view lock must be held.
 */
static
PMMVIEW
MiLocateSystemView(
    _In_ PMMSESSION Session,
    _In_ PVOID Base)
{
    ULONG Hash, Count = 0;
    ULONG_PTR Entry;

    Entry = (ULONG_PTR)Base >> 16;
    Hash = Entry % Session->SystemSpaceHashKey;
    while ((Session->SystemSpaceViewTable[Hash].Entry >> 16) != Entry)
    {
        if (++Hash >= Session->SystemSpaceHashSize)
        {
            /* Wrapping around twice means this is not a real mapping */
            Hash = 0;
            if (++Count == 2)
                KeBugCheckEx(DRIVER_UNMAPPING_INVALID_VIEW, (ULONG_PTR)Base, 1, 0, 0);
        }
    }

    return &Session->SystemSpaceViewTable[Hash];
}

/**
 * @brief Points the PTEs of a system view at prototype PTEs, from the first one not done yet.
 *
 * @param[in,out] View
 * System view, FilledPages grows with the PTEs set.
 *
 * @param[in] PteCount
 * Number of PTEs of the view.
 *
 * @return STATUS_INSUFFICIENT_RESOURCES if prototype PTEs could not be made.
 *
 * @remarks The system space view lock must be held. PTEs past the end of a file segment
 * stay empty until MiExtendSystemViews gets to them.
 */
static
NTSTATUS
MiAddMappedPtes(
    _Inout_ PMMVIEW View,
    _In_ ULONG_PTR PteCount)
{
    PCONTROL_AREA ControlArea = View->ControlArea;
    PMMPTE PointerPte, LastPte, ProtoPte, LastProtoPte;
    PMSUBSECTION Subsection;
    NTSTATUS Status;
    MMPTE TempPte;
    ULONG64 Page;

    ASSERT(ControlArea->u.Flags.GlobalOnlyPerSession == 0);
    ASSERT(ControlArea->u.Flags.Rom == 0);
    ASSERT(ControlArea->u.Flags.BeingDeleted == 0);
    ASSERT(PteCount != 0);

    PointerPte = MiAddressToPte((PVOID)(View->Entry & ~(MI_SYSTEM_VIEW_BUCKET_SIZE - 1)));
    LastPte = PointerPte + PteCount;
    PointerPte += View->FilledPages;

    while (PointerPte < LastPte)
    {
        Page = View->StartingPage + View->FilledPages;

        if (ControlArea->FilePointer)
        {
            if (Page >= ControlArea->Segment->TotalNumberOfPtes)
                break;

            Status = MiReferenceDataFileSubsection(ControlArea,
                                                   Page,
                                                   (BOOLEAN)(View->FilledPages == 0),
                                                   &Subsection);
            if (!NT_SUCCESS(Status))
                return Status;

            if (!Subsection)
                break;

            ProtoPte = &Subsection->SubsectionBase[Page - Subsection->StartingSector];
        }
        else
        {
            ASSERT(Page + (LastPte - PointerPte) <= ControlArea->Segment->TotalNumberOfPtes);

            /* System PTEs point straight at prototype PTEs, so the chunk must exist */
            KeAcquireGuardedMutex(&MmSectionCommitMutex);
            Status = MiBuildPagefileProtoPtes(ControlArea, Page, 1);
            KeReleaseGuardedMutex(&MmSectionCommitMutex);
            if (!NT_SUCCESS(Status))
                return Status;

            Subsection = (PMSUBSECTION)MiGetPagefileSubsection(ControlArea, Page);
            ProtoPte = &Subsection->SubsectionBase[Page - Subsection->StartingSector];
        }

        LastProtoPte = &Subsection->SubsectionBase[Subsection->PtesInSubsection];
        while ((PointerPte < LastPte) && (ProtoPte < LastProtoPte))
        {
            if (PointerPte->u.Long == 0)
            {
                MI_MAKE_PROTOTYPE_PTE(&TempPte, ProtoPte);
                TempPte.u.Proto.ReadOnly = View->ReadOnly;
                MI_WRITE_INVALID_PTE(PointerPte, TempPte);
            }

            PointerPte++;
            ProtoPte++;
            View->FilledPages++;
        }
    }

    return STATUS_SUCCESS;
}

VOID
NTAPI
MiFillSystemPageDirectory(IN PVOID Base,
                          IN SIZE_T NumberOfBytes)
{
    PMMPDE PointerPde, LastPde, SystemMapPde;
    MMPDE TempPde;
    PFN_NUMBER PageFrameIndex, ParentPage;
    KIRQL OldIrql;
    PAGED_CODE();

    /* Find the PDEs needed for this mapping */
    PointerPde = MiAddressToPde(Base);
    LastPde = MiAddressToPde((PVOID)((ULONG_PTR)Base + NumberOfBytes - 1));

#if (_MI_PAGING_LEVELS == 2)
    /* Find the system double-mapped PDE that describes this mapping */
    SystemMapPde = &MmSystemPagePtes[((ULONG_PTR)PointerPde & (SYSTEM_PD_SIZE - 1)) / sizeof(MMPTE)];
#else
    /* We don't have a double mapping */
    SystemMapPde = PointerPde;
#endif

    /* Use the PDE template and loop the PDEs */
    TempPde = ValidKernelPde;
    while (PointerPde <= LastPde)
    {
        /* Lock the PFN database */
        OldIrql = MiAcquirePfnLock();

        /* Check if we don't already have this PDE mapped */
        if (SystemMapPde->u.Hard.Valid == 0)
        {
            /* Grab a page for it */
            MI_SET_USAGE(MI_USAGE_PAGE_TABLE);
            MI_SET_PROCESS2(PsGetCurrentProcess()->ImageFileName);
            PageFrameIndex = MiRemoveZeroPage(MI_GET_NEXT_COLOR());
            ASSERT(PageFrameIndex);
            TempPde.u.Hard.PageFrameNumber = PageFrameIndex;

#if (_MI_PAGING_LEVELS == 2)
            ParentPage = MmSystemPageDirectory[(PointerPde - MiAddressToPde(NULL)) / PDE_PER_PAGE];
#else
            ParentPage = MiPdeToPpe(PointerPde)->u.Hard.PageFrameNumber;
#endif
            /* Initialize its PFN entry, with the parent system page directory page table */
            MiInitializePfnForOtherProcess(PageFrameIndex,
                                           (PMMPTE)PointerPde,
                                           ParentPage);

            /* Make the system PDE entry valid */
            MI_WRITE_VALID_PDE(SystemMapPde, TempPde);

            /* The system PDE entry might be the PDE itself, so check for this */
            if (PointerPde->u.Hard.Valid == 0)
            {
                /* It's different, so make the real PDE valid too */
                MI_WRITE_VALID_PDE(PointerPde, TempPde);
            }
        }

        /* Release the lock and keep going with the next PDE */
        MiReleasePfnLock(OldIrql);
        SystemMapPde++;
        PointerPde++;
    }
}

static
NTSTATUS
MiCheckPurgeAndUpMapCount(IN PCONTROL_AREA ControlArea,
                          IN BOOLEAN UserReference)
{
    KIRQL OldIrql;

    /* Lock the PFN database */
    OldIrql = MiAcquirePfnLock();

    /* Increase the reference counts, cache views are not user references */
    ControlArea->NumberOfMappedViews++;
    if (UserReference)
        ControlArea->NumberOfUserReferences++;
    else
        ControlArea->NumberOfSystemCacheViews++;
    ASSERT(ControlArea->NumberOfSectionReferences != 0);

    /* Release the PFN lock and return success */
    MiReleasePfnLock(OldIrql);
    return STATUS_SUCCESS;
}

static
VOID
MiSegmentDelete(IN PSEGMENT Segment)
{
    PCONTROL_AREA ControlArea;
    SEGMENT_FLAGS SegmentFlags;
    PSUBSECTION Subsection;
    PMMPTE PointerPte, LastPte, PteForProto;
    PMMPFN Pfn1;
    PFN_NUMBER PageFrameIndex;
    MMPTE TempPte;
    KIRQL OldIrql;

    /* Capture data */
    SegmentFlags = Segment->SegmentFlags;
    ControlArea = Segment->ControlArea;

    /* Make sure control area is on the right delete path */
    ASSERT(ControlArea->u.Flags.BeingDeleted == 1);
    ASSERT(ControlArea->WritableUserReferences == 0);

    /* These things are not supported yet */
    ASSERT(ControlArea->DereferenceList.Flink == NULL);
    ASSERT(!(ControlArea->u.Flags.Image) && !(ControlArea->u.Flags.File));
    ASSERT(ControlArea->u.Flags.GlobalOnlyPerSession == 0);
    ASSERT(ControlArea->u.Flags.Rom == 0);

    /* Lock the PFN database */
    OldIrql = MiAcquirePfnLock();

    /* Walk every subsection that has prototype PTEs, chunks never committed in have none */
    for (Subsection = (PSUBSECTION)(ControlArea + 1);
         Subsection != NULL;
         Subsection = Subsection->NextSubsection)
    {
        PointerPte = Subsection->SubsectionBase;
        if (!PointerPte)
            continue;

        LastPte = PointerPte + Subsection->PtesInSubsection;

        /* Check if the master PTE is invalid */
        PteForProto = MiAddressToPte(PointerPte);
        if (!PteForProto->u.Hard.Valid)
        {
            /* Fault it in */
            MiMakeSystemAddressValidPfn(PointerPte, OldIrql);
        }

        /* Loop all the PTEs of the subsection */
        while (PointerPte < LastPte)
        {
            /* Check if it's time to switch master PTEs if we passed a PDE boundary */
            if (MiIsPteOnPdeBoundary(PointerPte) &&
                (PointerPte != Subsection->SubsectionBase))
            {
                /* Check if the master PTE is invalid */
                PteForProto = MiAddressToPte(PointerPte);
                if (!PteForProto->u.Hard.Valid)
                {
                    /* Fault it in */
                    MiMakeSystemAddressValidPfn(PointerPte, OldIrql);
                }
            }

            /* This should be a prototype PTE */
            TempPte = *PointerPte;
            ASSERT(SegmentFlags.LargePages == 0);
            ASSERT(TempPte.u.Hard.Valid == 0);

            /*
             * This is a section backed by the pagefile. Now that it doesn't exist anymore,
             * we can give everything back to the system.
             */
            ASSERT(TempPte.u.Soft.Prototype == 0);

            if (TempPte.u.Soft.Transition == 1)
            {
                /* We can give the page back for other use */
                DPRINT("Releasing page for transition PTE %p\n", PointerPte);
                PageFrameIndex = PFN_FROM_PTE(&TempPte);
                Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);

                /* Only the modified page writer can still hold it */
                ASSERT(Pfn1->u3.ReferenceCount == Pfn1->u3.e1.WriteInProgress);

                /* The page table of prototype PTEs does not reference it anymore */
                MiDecrementShareCount(MI_PFN_ELEMENT(Pfn1->u4.PteFrame), Pfn1->u4.PteFrame);
                MI_SET_PFN_DELETED(Pfn1);

                /* A page being written out is freed once the write completes */
                if (Pfn1->u3.e1.WriteInProgress == 0)
                {
                    /* It should be in standby or modified list */
                    ASSERT((Pfn1->u3.e1.PageLocation == ModifiedPageList) ||
                           (Pfn1->u3.e1.PageLocation == StandbyPageList));

                    /* Unlink it and put it back in free list */
                    MiUnlinkPageFromList(Pfn1);

                    /* Temporarily mark this as active and make it free again */
                    Pfn1->u3.e1.PageLocation = ActiveAndValid;

                    MiReleasePageFileSpace(Pfn1->OriginalPte);
                    MiInsertPageInFreeList(PageFrameIndex);
                }
            }
            else if (TempPte.u.Soft.PageFileHigh != 0)
            {
                /* Paged out, only the paging file copy is left */
                MiReleasePageFileSpace(TempPte);
            }

            /* Zero the PTE and keep going */
            PointerPte->u.Long = 0;
            PointerPte++;
        }
    }

    /* Release the PFN lock */
    MiReleasePfnLock(OldIrql);

    /* A section without a file kept its pages in a paging file */
    if (ControlArea->FilePointer == NULL)
    {
        if (Segment->NumberOfCommittedPages)
            MiReturnCommitment(Segment->NumberOfCommittedPages);
        if ((ControlArea->u.Flags.Commit || ControlArea->u.Flags.Reserve) && Segment->u1.CommitJob)
        {
            PspReturnJobSharedCommit(Segment->u1.CommitJob, Segment->NumberOfCommittedPages);
            ObDereferenceObjectDeferDelete(Segment->u1.CommitJob);
        }
    }

    /* Chunks were allocated on their own, a single subsection lives in the segment */
    if (MiIsChunkedPagefileMap(ControlArea))
    {
        for (Subsection = (PSUBSECTION)(ControlArea + 1);
             Subsection != NULL;
             Subsection = Subsection->NextSubsection)
        {
            if (Subsection->SubsectionBase)
                ExFreePoolWithTag(Subsection->SubsectionBase, TAG_PAGEFILE_PROTOTYPES);
        }
    }

    /* Free the structures */
    ExFreePool(ControlArea);
    ExFreePool(Segment);
}

VOID
NTAPI
MiCheckControlArea(IN PCONTROL_AREA ControlArea,
                   IN KIRQL OldIrql)
{
    BOOLEAN DeleteSegment = FALSE;
    MI_ASSERT_PFN_LOCK_HELD();

    /* Check if this is the last reference or view */
    if (!(ControlArea->NumberOfMappedViews) &&
        !(ControlArea->NumberOfSectionReferences))
    {
        /* There should be no more user references either */
        ASSERT(ControlArea->NumberOfUserReferences == 0);

        if (ControlArea->FilePointer)
        {
            /* File data has to be written out first, that needs a thread able to wait */
            MiQueueDataFileCleanup(ControlArea);
        }
        else
        {
            /* The control area is being destroyed */
            ControlArea->u.Flags.BeingDeleted = TRUE;
            DeleteSegment = TRUE;
        }
    }

    /* Release the PFN lock */
    MiReleasePfnLock(OldIrql);

    /* Delete the segment if needed */
    if (DeleteSegment)
    {
        /* No more user write references at all */
        ASSERT(ControlArea->WritableUserReferences == 0);
        MiSegmentDelete(ControlArea->Segment);
    }
}

static
VOID
MiDereferenceControlArea(IN PCONTROL_AREA ControlArea,
                         IN BOOLEAN UserReference)
{
    KIRQL OldIrql;

    /* Lock the PFN database */
    OldIrql = MiAcquirePfnLock();

    /* Drop reference counts */
    ControlArea->NumberOfMappedViews--;
    if (UserReference)
        ControlArea->NumberOfUserReferences--;
    else
        ControlArea->NumberOfSystemCacheViews--;

    /* Check if it's time to delete the CA. This releases the lock */
    MiCheckControlArea(ControlArea, OldIrql);
}

VOID
NTAPI
MiRemoveMappedView(IN PEPROCESS CurrentProcess,
                   IN PMMVAD Vad)
{
    KIRQL OldIrql;
    PCONTROL_AREA ControlArea;
    PETHREAD CurrentThread = PsGetCurrentThread();

    /* Get the control area */
    ControlArea = Vad->ControlArea;

    /* We only support non-extendable regular and image sections */
    ASSERT((Vad->u.VadFlags.VadType == VadNone) || (Vad->u.VadFlags.VadType == VadImageMap));
    ASSERT(Vad->u2.VadFlags2.ExtendableFile == FALSE);
    ASSERT(ControlArea);

    /* Delete the actual virtual memory pages */
    MiDeleteVirtualAddresses(Vad->StartingVpn << PAGE_SHIFT,
                             (Vad->EndingVpn << PAGE_SHIFT) | (PAGE_SIZE - 1),
                             Vad);

    /* Release the working set */
    MiUnlockProcessWorkingSetUnsafe(CurrentProcess, CurrentThread);

    /* A data file view held the prototype PTEs of its pages */
    if (ControlArea->FilePointer && !ControlArea->u.Flags.Image)
    {
        MiDereferenceDataFileView(ControlArea,
                                  ((ULONG64)Vad->u2.VadFlags2.FileOffset << 16) >> PAGE_SHIFT,
                                  Vad->EndingVpn - Vad->StartingVpn + 1);
    }

    /* Lock the PFN database */
    OldIrql = MiAcquirePfnLock();

    /* Remove references */
    ControlArea->NumberOfMappedViews--;
    ControlArea->NumberOfUserReferences--;

    /* Check if it should be destroyed */
    MiCheckControlArea(ControlArea, OldIrql);
}

/**
 * @brief Unmaps a view of a section from a process.
 *
 * @param[in] Process
 * The process the view is mapped in.
 *
 * @param[in] BaseAddress
 * Any address inside the view.
 *
 * @param[in] Flags
 * Nonzero when the caller already holds the address space lock.
 *
 * @param[in] PreservePlaceholder
 * Leave a placeholder in place of a view that replaced one.
 */
static
NTSTATUS
MiUnmapViewOfSection(
    _In_ PEPROCESS Process,
    _In_ PVOID BaseAddress,
    _In_ ULONG Flags,
    _In_ BOOLEAN PreservePlaceholder)
{
    BOOLEAN Attached = FALSE;
    KAPC_STATE ApcState;
    PMMVAD Vad, Placeholder = NULL;
    PVOID DbgBase = NULL;
    SIZE_T RegionSize;
    NTSTATUS Status;
    PCONTROL_AREA ControlArea;
    KIRQL OldIrql;
    PETHREAD CurrentThread = PsGetCurrentThread();
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    PAGED_CODE();

    /* Check if we need to lock the address space */
    if (!Flags) MmLockAddressSpace(&Process->Vm);

    /* Find the VAD for the address and make sure it's a section VAD */
    Vad = MiLocateVad(&Process->VadRoot, BaseAddress);
    if (!(Vad) || (Vad->u.VadFlags.PrivateMemory))
    {
        /* Couldn't find it, or invalid VAD, fail */
        DPRINT1("No VAD or invalid VAD: %s unmapping %p, VAD type %lu private %lu\n",
                Process->ImageFileName, BaseAddress,
                Vad ? (ULONG)Vad->u.VadFlags.VadType : MAXULONG,
                Vad ? (ULONG)Vad->u.VadFlags.PrivateMemory : MAXULONG);
        if (!Flags) MmUnlockAddressSpace(&Process->Vm);
        return STATUS_NOT_MAPPED_VIEW;
    }

    /* Check if we should attach to the process */
    if (CurrentProcess != Process)
    {
        /* The process is different, do an attach */
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    /* Check if the process is already dead */
    if (Process->VmDeleted)
    {
        /* Fail the call */
        DPRINT1("Process died!\n");
        if (!Flags) MmUnlockAddressSpace(&Process->Vm);
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto Quickie;
    }

    /* We should be attached */
    ASSERT(Process == PsGetCurrentProcess());

    /* Only a view that took the place of a placeholder can give it back */
    if (PreservePlaceholder && !Vad->u.VadFlags.ReplacedPlaceholder)
    {
        DPRINT1("View at %p did not replace a placeholder\n", BaseAddress);
        if (!Flags) MmUnlockAddressSpace(&Process->Vm);
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Quickie;
    }

    /* We need the base address for the debugger message on image-backed VADs */
    if (Vad->u.VadFlags.VadType == VadImageMap)
    {
        DbgBase = (PVOID)(Vad->StartingVpn << PAGE_SHIFT);
    }

    /* Compute the size of the VAD region */
    RegionSize = PAGE_SIZE + ((Vad->EndingVpn - Vad->StartingVpn) << PAGE_SHIFT);

    /* A view a driver keeps read only or mapped stays until it is given back */
    if (MiVadIsHeldMapped(Vad))
    {
        DPRINT1("Trying to unmap a view a driver holds\n");
        if (!Flags)
            MmUnlockAddressSpace(&Process->Vm);
        Status = STATUS_INVALID_PAGE_PROTECTION;
        goto Quickie;
    }

    /* For SEC_NO_CHANGE sections, we need some extra checks */
    if (Vad->u.VadFlags.NoChange == 1)
    {
        /* Are we allowed to mess with this VAD? */
        Status = MiCheckSecuredVad(Vad,
                                   (PVOID)(Vad->StartingVpn << PAGE_SHIFT),
                                   RegionSize,
                                   MM_DELETE_CHECK);
        if (!NT_SUCCESS(Status))
        {
            /* We failed */
            DPRINT1("Trying to unmap protected VAD!\n");
            if (!Flags) MmUnlockAddressSpace(&Process->Vm);
            goto Quickie;
        }
    }

    /* Not currently supported */
    ASSERT(Vad->u.VadFlags.VadType != VadRotatePhysical);

    /* The view leaves a placeholder behind, which needs a VAD of its own */
    if (PreservePlaceholder)
    {
        Status = MiAllocatePlaceholderVad(Process, Vad->StartingVpn, Vad->EndingVpn, &Placeholder);
        if (!NT_SUCCESS(Status))
        {
            if (!Flags) MmUnlockAddressSpace(&Process->Vm);
            goto Quickie;
        }
    }

    /* Nothing a driver held outlives the view */
    MiFreeSecuredRanges(Vad);

    /* Give back what the view was charged for its own pages */
    if (Vad->u.VadFlags.CommitCharge != 0)
    {
        MiReturnCommitment(Vad->u.VadFlags.CommitCharge);
        PspReturnProcessCommit(Process, Vad->u.VadFlags.CommitCharge);
        Vad->u.VadFlags.CommitCharge = 0;
    }

    /* Lock the working set */
    MiLockProcessWorkingSetUnsafe(Process, CurrentThread);

    /* Remove the VAD */
    ASSERT(Process->VadRoot.NumberGenericTableElements >= 1);
    MiRemoveNode((PMMADDRESS_NODE)Vad, &Process->VadRoot);
    PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));

    /* The pages go back to being a placeholder, so nobody else can take them meanwhile */
    if (Placeholder)
        MiInsertVad(Placeholder, &Process->VadRoot);

    /* Physical memory views only have their PTEs to go */
    if (Vad->u.VadFlags.VadType == VadDevicePhysicalMemory)
    {
        MiDeletePhysicalViewAddresses(Vad->StartingVpn << PAGE_SHIFT,
                                      (Vad->EndingVpn << PAGE_SHIFT) | (PAGE_SIZE - 1));
        MiUnlockProcessWorkingSetUnsafe(Process, CurrentThread);

        Process->VirtualSize -= RegionSize;
        if (!Flags) MmUnlockAddressSpace(&Process->Vm);

        ExFreePool(Vad);
        Status = STATUS_SUCCESS;
        goto Quickie;
    }

    /*
     * A file section may go away with this view, which is only done once the locks are gone.
     * A paging file section can be freed by its last view, so it is not touched after that.
     */
    ControlArea = Vad->ControlArea;
    if (ControlArea->FilePointer)
    {
        OldIrql = MiAcquirePfnLock();
        MiReferenceDataFileMapForIoUnsafe(ControlArea);
        MiReleasePfnLock(OldIrql);
    }
    else
    {
        ControlArea = NULL;
    }

    /* Remove the PTEs for this view, which also releases the working set lock */
    MiRemoveMappedView(Process, Vad);

    /* FIXME: Remove commitment */

    /* Update performance counter and release the lock, a placeholder keeps the range reserved */
    if (!Placeholder) Process->VirtualSize -= RegionSize;
    if (!Flags) MmUnlockAddressSpace(&Process->Vm);

    if (ControlArea)
        MiDereferenceDataFileMapForIo(ControlArea);

    /* Destroy the VAD and return success */
    ExFreePool(Vad);
    Status = STATUS_SUCCESS;

    /* Failure and success case -- send debugger message, detach, and return */
Quickie:
    if (DbgBase) DbgkUnMapViewOfSection(DbgBase);
    if (Attached) KeUnstackDetachProcess(&ApcState);
    return Status;
}

/**
 * @brief
 * Tells whether a session page table already exists.
 *
 * @param[in] PointerPde
 * The PDE of the address, in the current process.
 *
 * @param[in] Index
 * The index of that PDE from the start of session space.
 *
 * @return
 * TRUE if the session has a page table there.
 *
 * @remarks
 * On x86 the PDEs live in each process and are filled in lazily, so the
 * session copy is the one to ask. On amd64 the page directory belongs to
 * the session and is the same in every process.
 */
FORCEINLINE
BOOLEAN
MiSessionHasPageTable(
    _In_ PMMPDE PointerPde,
    _In_ ULONG Index)
{
#ifdef _WIN64
    UNREFERENCED_PARAMETER(Index);
    return (PointerPde->u.Hard.Valid != 0);
#else
    UNREFERENCED_PARAMETER(PointerPde);
    return (MmSessionSpace->PageTables[Index].u.Long != 0);
#endif
}

NTSTATUS
NTAPI
MiSessionCommitPageTables(IN PVOID StartVa,
                          IN PVOID EndVa)
{
    KIRQL OldIrql;
    ULONG Color, Index;
    PMMPDE StartPde, EndPde;
    MMPDE TempPde = ValidKernelPdeLocal;
    PMMPFN Pfn1;
    PFN_NUMBER PageCount = 0, ActualPages = 0, PageFrameNumber;

    /* Windows sanity checks */
    ASSERT(StartVa >= (PVOID)MmSessionBase);
    ASSERT(EndVa < (PVOID)MiSessionSpaceEnd);
    ASSERT(PAGE_ALIGN(EndVa) == EndVa);

    /* Get the start and end PDE, then loop each one */
    StartPde = MiAddressToPde(StartVa);
    EndPde = MiAddressToPde((PVOID)((ULONG_PTR)EndVa - 1));
    Index = (ULONG)(((ULONG_PTR)StartVa - (ULONG_PTR)MmSessionBase) / PDE_MAPPED_VA);
    while (StartPde <= EndPde)
    {
        /* If we don't already have a page table for it, increment count */
        if (!MiSessionHasPageTable(StartPde, Index)) PageCount++;

        /* Move to the next one */
        StartPde++;
        Index++;
    }

    /* If there's no page tables to create, bail out */
    if (PageCount == 0) return STATUS_SUCCESS;

    /* Reset the start PDE and index */
    StartPde = MiAddressToPde(StartVa);
    Index = (ULONG)(((ULONG_PTR)StartVa - (ULONG_PTR)MmSessionBase) / PDE_MAPPED_VA);

    /* Loop each PDE while holding the working set lock */
//  MiLockWorkingSet(PsGetCurrentThread(),
//                   &MmSessionSpace->GlobalVirtualAddress->Vm);
    while (StartPde <= EndPde)
    {
        /* Check if we already have a page table */
        if (!MiSessionHasPageTable(StartPde, Index))
        {
            /* We don't, so the PDE shouldn't be ready yet */
            ASSERT(StartPde->u.Hard.Valid == 0);

            /* ReactOS check to avoid MiEnsureAvailablePageOrWait */
            ASSERT(MmAvailablePages >= 32);

            /* Acquire the PFN lock and grab a zero page */
            OldIrql = MiAcquirePfnLock();
            MI_SET_USAGE(MI_USAGE_PAGE_TABLE);
            MI_SET_PROCESS2(PsGetCurrentProcess()->ImageFileName);
            Color = (++MmSessionSpace->Color) & MmSecondaryColorMask;
            PageFrameNumber = MiRemoveZeroPage(Color);
            TempPde.u.Hard.PageFrameNumber = PageFrameNumber;
            MI_WRITE_VALID_PDE(StartPde, TempPde);

#ifndef _WIN64
            /* Write the page table in session space structure */
            ASSERT(MmSessionSpace->PageTables[Index].u.Long == 0);
            MmSessionSpace->PageTables[Index] = TempPde;
#endif

            /* Initialize the PFN */
            MiInitializePfnForOtherProcess(PageFrameNumber,
                                           StartPde,
                                           MmSessionSpace->SessionPageDirectoryIndex);

            /* And now release the lock */
            MiReleasePfnLock(OldIrql);

            /* Get the PFN entry and make sure there's no event for it */
            Pfn1 = MI_PFN_ELEMENT(PageFrameNumber);
            ASSERT(Pfn1->u1.Event == NULL);

            /* Increment the number of pages */
            ActualPages++;
        }

        /* Move to the next PDE */
        StartPde++;
        Index++;
    }

    /* Make sure we didn't do more pages than expected */
    ASSERT(ActualPages <= PageCount);

    /* Release the working set lock */
//  MiUnlockWorkingSet(PsGetCurrentThread(),
//                     &MmSessionSpace->GlobalVirtualAddress->Vm);


    /* If we did at least one page... */
    if (ActualPages)
    {
        /* Update the performance counters! */
        InterlockedExchangeAddSizeT(&MmSessionSpace->NonPageablePages, ActualPages);
        InterlockedExchangeAddSizeT(&MmSessionSpace->CommittedPages, ActualPages);
    }

    /* Return status */
    return STATUS_SUCCESS;
}

static
NTSTATUS
MiUnmapViewInSystemSpace(
    _In_ PMMSESSION Session,
    _In_ PVOID MappedBase);

NTSTATUS
MiMapViewInSystemSpace(
    _In_ PVOID Section,
    _In_ PMMSESSION Session,
    _Outptr_result_bytebuffer_ (*ViewSize) PVOID *MappedBase,
    _Inout_ PSIZE_T ViewSize,
    _Inout_ PLARGE_INTEGER SectionOffset)
{
    PVOID Base;
    PCONTROL_AREA ControlArea;
    ULONG Buckets;
    LONGLONG SectionSize;
    NTSTATUS Status;
    BOOLEAN UserReference, ReadOnly;
    ULONG PageOffset;
    PAGED_CODE();

    /* Get the control area, only data can be mapped in system space */
    ControlArea = ((PSECTION)Section)->Segment->ControlArea;
    if (ControlArea->u.Flags.Image || ControlArea->u.Flags.PhysicalMemory)
        return STATUS_NOT_MAPPED_DATA;

    ASSERT(ControlArea->u.Flags.GlobalOnlyPerSession == 0);
    ASSERT(ControlArea->u.Flags.Rom == 0);
    ASSERT(ControlArea->u.Flags.WasPurged == 0);

    /* Views of sections the cache manager made do not hold the file for truncation */
    UserReference = (BOOLEAN)((PSECTION)Section)->u.Flags.UserReference;
    ReadOnly = (BOOLEAN)!(((PSECTION)Section)->InitialPageProtection &
                          (PAGE_READWRITE | PAGE_EXECUTE_READWRITE));

    /* Increase the reference and map count on the control area, no purges yet */
    Status = MiCheckPurgeAndUpMapCount(ControlArea, UserReference);
    ASSERT(NT_SUCCESS(Status));

    /* Get the section size at creation time */
    SectionSize = ((PSECTION)Section)->SizeOfSection.QuadPart;

    /* Views start on a page, the part of the first page before the offset is mapped too */
    PageOffset = SectionOffset->LowPart & (PAGE_SIZE - 1);
    SectionOffset->LowPart &= ~(PAGE_SIZE - 1);
    if (*ViewSize)
        *ViewSize += PageOffset;

    /* If the caller didn't specify a view size, assume until the end of the section */
    if (!(*ViewSize))
    {
        /* Check for overflow first */
        if ((SectionOffset->QuadPart > SectionSize) ||
            ((SectionSize - SectionOffset->QuadPart) > SIZE_T_MAX))
        {
            DPRINT1("Section end is too far away from the specified offset.\n");
            MiDereferenceControlArea(ControlArea, UserReference);
            return STATUS_INVALID_VIEW_SIZE;
        }
        *ViewSize = SectionSize - SectionOffset->QuadPart;
    }

    /* Check overflow */
    if ((SectionOffset->QuadPart + *ViewSize) < SectionOffset->QuadPart)
    {
        DPRINT1("Integer overflow between size & offset!\n");
        MiDereferenceControlArea(ControlArea, UserReference);
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* Check if the caller wanted a larger section than the view */
    if (ControlArea->FilePointer)
    {
        /* The cache maps whole chunks, the part past the end is filled when the file grows */
        if (SectionOffset->QuadPart > SectionSize)
        {
            DPRINT1("View starts past the end of the section\n");
            MiDereferenceControlArea(ControlArea, UserReference);
            return STATUS_INVALID_VIEW_SIZE;
        }
    }
    else if (SectionOffset->QuadPart + *ViewSize > SectionSize)
    {
        /* Fail */
        DPRINT1("View is too large\n");
        MiDereferenceControlArea(ControlArea, UserReference);
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* Get the number of 64K buckets required for this mapping */
    Buckets = (ULONG)(*ViewSize / MI_SYSTEM_VIEW_BUCKET_SIZE);
    if (*ViewSize & (MI_SYSTEM_VIEW_BUCKET_SIZE - 1)) Buckets++;

    /* Check if the view is more than 4GB large */
    if ((*ViewSize == 0) || (Buckets >= MI_SYSTEM_VIEW_BUCKET_SIZE))
    {
        /* Fail */
        DPRINT1("View is too large\n");
        MiDereferenceControlArea(ControlArea, UserReference);
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* Insert this view into system space and get a base address for it */
    Base = MiInsertInSystemSpace(Session,
                                 Buckets,
                                 ControlArea,
                                 (ULONG_PTR)(SectionOffset->QuadPart >> PAGE_SHIFT),
                                 UserReference,
                                 ReadOnly);
    if (!Base)
    {
        /* Fail */
        DPRINT("Out of system space\n");
        MiDereferenceControlArea(ControlArea, UserReference);
        return STATUS_NO_MEMORY;
    }

    /* What's the underlying session? */
    if (Session == &MmSession)
    {
        /* Create the PDEs needed for this mapping, and double-map them if needed */
        MiFillSystemPageDirectory(Base, Buckets * MI_SYSTEM_VIEW_BUCKET_SIZE);
        Status = STATUS_SUCCESS;
    }
    else
    {
        /* Create the PDEs needed for this mapping */
        Status = MiSessionCommitPageTables(Base,
                                           (PVOID)((ULONG_PTR)Base +
                                           Buckets * MI_SYSTEM_VIEW_BUCKET_SIZE));
        ASSERT(NT_SUCCESS(Status));
    }

    /* Point the view at the prototype PTEs, a file gets them made for the pages the view reaches */
    KeAcquireGuardedMutex(Session->SystemSpaceViewLockPointer);
    Status = MiAddMappedPtes(MiLocateSystemView(Session, Base), BYTES_TO_PAGES(*ViewSize));
    KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("No prototype PTEs for a view of control area %p\n", ControlArea);
        MiUnmapViewInSystemSpace(Session, Base);
        return Status;
    }

    /* Return the base address of the mapping and success */
    *MappedBase = Base;
    return STATUS_SUCCESS;
}

/**
 * @brief Lets system views of a file section use pages the segment just got.
 *
 * @param[in] ControlArea
 * Data control area that was extended.
 *
 * @return STATUS_INSUFFICIENT_RESOURCES if prototype PTEs could not be made.
 */
NTSTATUS
NTAPI
MiExtendSystemViews(
    _In_ PCONTROL_AREA ControlArea)
{
    PMMSESSION Session = &MmSession;
    NTSTATUS Status = STATUS_SUCCESS, ViewStatus;
    ULONG_PTR PteCount;
    PMMVIEW View;
    ULONG i;

    PAGED_CODE();
    ASSERT(ControlArea->FilePointer != NULL);

    KeAcquireGuardedMutex(Session->SystemSpaceViewLockPointer);

    for (i = 0; i < Session->SystemSpaceHashSize; i++)
    {
        View = &Session->SystemSpaceViewTable[i];
        if (!View->Entry || (View->ControlArea != ControlArea))
            continue;

        /* The view covers its whole buckets, the part past the end it reached so far has PTEs to fill */
        PteCount = (View->Entry & (MI_SYSTEM_VIEW_BUCKET_SIZE - 1)) *
                   (MI_SYSTEM_VIEW_BUCKET_SIZE >> PAGE_SHIFT);
        if (View->FilledPages >= PteCount)
            continue;

        ViewStatus = MiAddMappedPtes(View, PteCount);
        if (NT_SUCCESS(Status))
            Status = ViewStatus;
    }

    KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
    return Status;
}

BOOLEAN
NTAPI
MiChargeSectionPages(
    _In_ PSEGMENT Segment,
    _In_ SIZE_T Pages)
{
    if (!Pages)
        return TRUE;
    if (!MiChargeCommitment(Pages))
        return FALSE;
    if (!PspChargeJobSharedCommit(Segment->u1.CommitJob, Pages))
    {
        MiReturnCommitment(Pages);
        return FALSE;
    }
    return TRUE;
}

static
NTSTATUS
MiMapViewOfDataSection(
    _In_ PCONTROL_AREA ControlArea,
    _In_ PEPROCESS Process,
    _Outptr_result_bytebuffer_(*ViewSize) _Pre_opt_valid_ PVOID *BaseAddress,
    _Inout_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_ PSECTION Section,
    _In_range_(ViewShare, ViewUnmap) SECTION_INHERIT InheritDisposition,
    _In_ ULONG ProtectionMask,
    _In_ SIZE_T CommitSize,
    _In_ ULONG_PTR ZeroBits,
    _In_ ULONG AllocationType)
{
    PMMVAD_LONG Vad;
    ULONG_PTR StartAddress;
    ULONG_PTR ViewSizeInPages;
    PSUBSECTION Subsection;
    PMSUBSECTION MappedSubsection;
    PSEGMENT Segment;
    PFN_NUMBER PteOffset, LastIndex, Page;
    NTSTATUS Status;
    ULONG QuotaCharge = 0, QuotaExcess = 0;
    PMMPTE PointerPte, FirstProtoPte;
    MMPTE TempPte;
    ULONG Granularity = MM_VIRTMEM_GRANULARITY;

    DPRINT("Mapping ARM3 data section\n");

    /* Check for invalid inherit disposition */
    ASSERT((InheritDisposition >= ViewShare) && (InheritDisposition <= ViewUnmap));

    /* Get the segment for this section */
    Segment = ControlArea->Segment;

#ifdef _M_IX86
    /* ALlow being less restrictive on x86. */
    if (AllocationType & MEM_DOS_LIM)
        Granularity = PAGE_SIZE;
#endif

    /* One can only reserve a file-based mapping, not shared memory! */
    if ((AllocationType & MEM_RESERVE) && !(ControlArea->FilePointer))
    {
        return STATUS_INVALID_PARAMETER_9;
    }

    /* First, increase the map count. No purging is supported yet */
    Status = MiCheckPurgeAndUpMapCount(ControlArea, TRUE);
    if (!NT_SUCCESS(Status)) return Status;

    /* Check if the caller specified the view size */
    if (!(*ViewSize))
    {
        LONGLONG ViewSizeLL;

        /* The caller did not, so pick a 64K aligned view size based on the offset */
        SectionOffset->LowPart &= ~(_64K - 1);

        /* Calculate size and make sure this fits */
        if (!NT_SUCCESS(RtlLongLongSub(Section->SizeOfSection.QuadPart, SectionOffset->QuadPart, &ViewSizeLL))
            || !NT_SUCCESS(RtlLongLongToSIZET(ViewSizeLL, ViewSize))
            || (*ViewSize > MAXLONG_PTR))
        {
            MiDereferenceControlArea(ControlArea, TRUE);
            return STATUS_INVALID_VIEW_SIZE;
        }
    }
    else
    {
        /* A size was specified, align it to a 64K boundary
         * and check for overflow or huge value. */
        if (!NT_SUCCESS(RtlSIZETAdd(*ViewSize, SectionOffset->LowPart & (_64K - 1), ViewSize))
            || (*ViewSize > MAXLONG_PTR))
        {
            MiDereferenceControlArea(ControlArea, TRUE);
            return STATUS_INVALID_VIEW_SIZE;
        }

        /* Align the offset as well to make this an aligned map */
        SectionOffset->LowPart &= ~((ULONG)_64K - 1);
    }

    /* We must be dealing with a 64KB aligned offset. This is a Windows ASSERT */
    ASSERT((SectionOffset->LowPart & ((ULONG)_64K - 1)) == 0);

    /* Windows ASSERTs for this flag */
    ASSERT(ControlArea->u.Flags.GlobalOnlyPerSession == 0);

    /* Get the subsection. We don't support LARGE_CONTROL_AREA in ARM3 */
    ASSERT(ControlArea->u.Flags.Rom == 0);

    /* Sections with extended segments are not supported in ARM3 */
    ASSERT(Segment->SegmentFlags.TotalNumberOfPtes4132 == 0);

    /* Within this section, figure out which PTEs will describe the view */
    PteOffset = (PFN_NUMBER)(SectionOffset->QuadPart >> PAGE_SHIFT);

    /* The offset must be in this segment's PTE chunk and it must be valid. Windows ASSERTs */
    ASSERT(PteOffset < Segment->TotalNumberOfPtes);
    ASSERT(((SectionOffset->QuadPart + *ViewSize + PAGE_SIZE - 1) >> PAGE_SHIFT) >= PteOffset);

    /* Calculate how many pages the region spans */
    ViewSizeInPages = BYTES_TO_PAGES(*ViewSize);

    if (ControlArea->FilePointer)
    {
        /* File data lives in chained subsections, the view keeps the prototype PTEs it reaches */
        Status = MiReferenceDataFileView(ControlArea, PteOffset, ViewSizeInPages);
        if (!NT_SUCCESS(Status))
        {
            MiDereferenceControlArea(ControlArea, TRUE);
            return Status;
        }

        FirstProtoPte = MiGetDataFileProtoPte(ControlArea, PteOffset, &MappedSubsection);
        ASSERT(FirstProtoPte != NULL);
        Subsection = (PSUBSECTION)MappedSubsection;
    }
    else
    {
        /* Compute how much commit space the segment will take */
        if ((CommitSize) && (Segment->NumberOfCommittedPages < Segment->TotalNumberOfPtes))
        {
            QuotaCharge = BYTES_TO_PAGES(CommitSize);
        }

        /* The VAD points into the chunk the view starts in, pages committed now need theirs too */
        KeAcquireGuardedMutex(&MmSectionCommitMutex);
        Status = MiBuildPagefileProtoPtes(ControlArea, PteOffset, max(QuotaCharge, 1));
        KeReleaseGuardedMutex(&MmSectionCommitMutex);
        if (!NT_SUCCESS(Status))
        {
            MiDereferenceControlArea(ControlArea, TRUE);
            return Status;
        }

        Subsection = MiGetPagefileSubsection(ControlArea, PteOffset);
        FirstProtoPte = &Subsection->SubsectionBase[PteOffset - Subsection->StartingSector];
    }

    /* ARM3 does not currently support large pages */
    ASSERT(Segment->SegmentFlags.LargePages == 0);

    /* A VAD can now be allocated. Do so and zero it out */
    /* FIXME: we are allocating a LONG VAD for ReactOS compatibility only */
    ASSERT((AllocationType & MEM_RESERVE) == 0); /* ARM3 does not support this */
    Vad = ExAllocatePoolWithTag(NonPagedPool, sizeof(MMVAD_LONG), 'ldaV');
    if (!Vad)
    {
        if (ControlArea->FilePointer)
            MiDereferenceDataFileView(ControlArea, PteOffset, ViewSizeInPages);
        MiDereferenceControlArea(ControlArea, TRUE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Vad, sizeof(MMVAD_LONG));
    Vad->u4.Banked = (PVOID)(ULONG_PTR)0xDEADBABEDEADBABEULL;

    /* Long enough for MmSecureVirtualMemory to use u3 */
    Vad->u2.VadFlags2.LongVad = 1;

    /* Write all the data required in the VAD for handling a fault */
    Vad->ControlArea = ControlArea;
    Vad->u.VadFlags.CommitCharge = 0;
    Vad->u.VadFlags.Protection = ProtectionMask;
    Vad->u2.VadFlags2.FileOffset = (ULONG)(SectionOffset->QuadPart >> 16);
    Vad->u2.VadFlags2.Inherit = (InheritDisposition == ViewShare);
    if ((AllocationType & SEC_NO_CHANGE) || (Section->u.Flags.NoChange))
    {
        /* This isn't really implemented yet, but handle setting the flag */
        Vad->u.VadFlags.NoChange = 1;
        Vad->u2.VadFlags2.SecNoChange = 1;
    }

    /* Finally, write down the first and last prototype PTE of the first subsection */
    Vad->FirstPrototypePte = FirstProtoPte;
    LastIndex = (FirstProtoPte - Subsection->SubsectionBase) + ViewSizeInPages - 1;
    if (LastIndex >= Subsection->PtesInSubsection)
        LastIndex = Subsection->PtesInSubsection - 1;
    Vad->LastContiguousPte = &Subsection->SubsectionBase[LastIndex];

    /* Make sure the prototype PTE ranges make sense, this is a Windows ASSERT */
    ASSERT(Vad->FirstPrototypePte <= Vad->LastContiguousPte);

    /* Pages past the first subsection are found through the offset the VAD records */
    if ((LastIndex - (FirstProtoPte - Subsection->SubsectionBase) + 1 < ViewSizeInPages) &&
        ((ULONG64)Vad->u2.VadFlags2.FileOffset != ((ULONG64)SectionOffset->QuadPart >> 16)))
    {
        ExFreePoolWithTag(Vad, 'ldaV');
        if (ControlArea->FilePointer)
            MiDereferenceDataFileView(ControlArea, PteOffset, ViewSizeInPages);
        MiDereferenceControlArea(ControlArea, TRUE);
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* FIXME: Should setup VAD bitmap */
    Status = STATUS_SUCCESS;

    /* Check if anything was committed */
    if (QuotaCharge)
    {
        /* Pick the template PTE */
        TempPte = Segment->SegmentPteTemplate;

        KeAcquireGuardedMutex(&MmSectionCommitMutex);
        for (Page = PteOffset; Page < PteOffset + QuotaCharge; Page++)
        {
            PointerPte = MiGetPagefileProtoPte(ControlArea, Page);
            if (PointerPte->u.Long)
                QuotaExcess++;
        }

        if (!MiChargeSectionPages(Segment, QuotaCharge - QuotaExcess))
        {
            KeReleaseGuardedMutex(&MmSectionCommitMutex);
            ExFreePoolWithTag(Vad, 'ldaV');
            MiDereferenceControlArea(ControlArea, TRUE);
            return STATUS_COMMITMENT_LIMIT;
        }
        for (Page = PteOffset; Page < PteOffset + QuotaCharge; Page++)
        {
            PointerPte = MiGetPagefileProtoPte(ControlArea, Page);
            if (!PointerPte->u.Long)
                MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        }
        QuotaCharge -= QuotaExcess;
        Segment->NumberOfCommittedPages += QuotaCharge;
        ASSERT(Segment->NumberOfCommittedPages <= Segment->TotalNumberOfPtes);

        /* Now that we're done, release the lock */
        KeReleaseGuardedMutex(&MmSectionCommitMutex);
    }

    /* Is it SEC_BASED, or did the caller manually specify an address? */
    if (*BaseAddress != NULL)
    {
        /* Just align what the caller gave us */
        StartAddress = ALIGN_DOWN_BY((ULONG_PTR)*BaseAddress, Granularity);
    }
    else if (Section->Address.StartingVpn != 0)
    {
        /* It is a SEC_BASED mapping, use the address that was generated */
        StartAddress = Section->Address.StartingVpn + SectionOffset->LowPart;
    }
    else
    {
        StartAddress = 0;
    }

    Status = PsChargeProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Vad, 'ldaV');
        if (ControlArea->FilePointer)
            MiDereferenceDataFileView(ControlArea, PteOffset, ViewSizeInPages);
        MiDereferenceControlArea(ControlArea, TRUE);
        return Status;
    }

    /* Insert the VAD */
    Status = MiInsertVadEx((PMMVAD)Vad,
                           &StartAddress,
                           ViewSizeInPages * PAGE_SIZE,
                           MAXULONG_PTR >> ZeroBits,
                           Granularity,
                           AllocationType);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Vad, 'ldaV');
        if (ControlArea->FilePointer)
            MiDereferenceDataFileView(ControlArea, PteOffset, ViewSizeInPages);
        MiDereferenceControlArea(ControlArea, TRUE);

        PsReturnProcessNonPagedPoolQuota(PsGetCurrentProcess(), sizeof(MMVAD_LONG));
        return Status;
    }

    /* Windows stores this for accounting purposes, do so as well */
    if (!Segment->u2.FirstMappedVa) Segment->u2.FirstMappedVa = (PVOID)StartAddress;

    /* Finally, let the caller know where, and for what size, the view was mapped */
    *ViewSize = ViewSizeInPages * PAGE_SIZE;
    *BaseAddress = (PVOID)StartAddress;
    DPRINT("Start and region: 0x%p, 0x%p\n", *BaseAddress, *ViewSize);
    return STATUS_SUCCESS;
}

/**
 * @brief Maps a whole image section into the current process.
 *
 * @param[in] ControlArea
 * Image control area.
 *
 * @param[in] Process
 * Current process.
 *
 * @param[in,out] BaseAddress
 * Address wanted or NULL for the image base, receives where the image was mapped.
 *
 * @param[out] ViewSize
 * Receives the size of the image.
 *
 * @param[in] Section
 * Section being mapped.
 *
 * @param[in] InheritDisposition
 * Whether child processes get the view.
 *
 * @param[in] ZeroBits
 * High address bits that must be clear when the image moves.
 *
 * @param[in] AllocationType
 * MEM_TOP_DOWN picks the highest free address when the image moves.
 *
 * @return STATUS_IMAGE_NOT_AT_BASE when the image is not at its preferred base.
 */
static
NTSTATUS
MiMapViewOfImageSection(
    _In_ PCONTROL_AREA ControlArea,
    _In_ PEPROCESS Process,
    _Inout_ PVOID *BaseAddress,
    _Out_ PSIZE_T ViewSize,
    _In_ PSECTION Section,
    _In_range_(ViewShare, ViewUnmap) SECTION_INHERIT InheritDisposition,
    _In_ ULONG_PTR ZeroBits,
    _In_ ULONG AllocationType)
{
    PSEGMENT Segment = ControlArea->Segment;
    PSECTION_IMAGE_INFORMATION ImageInformation;
    ULONG_PTR StartAddress;
    SIZE_T ImageSize;
    PMMVAD_LONG Vad;
    NTSTATUS Status;

    ASSERT(ControlArea->u.Flags.Image == 1);
    ASSERT(Process == PsGetCurrentProcess());

    ImageSize = (SIZE_T)Segment->SizeOfSegment;

    Status = MiCheckPurgeAndUpMapCount(ControlArea, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    Vad = ExAllocatePoolWithTag(NonPagedPool, sizeof(MMVAD_LONG), 'ldaV');
    if (!Vad)
    {
        MiDereferenceControlArea(ControlArea, TRUE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Vad, sizeof(MMVAD_LONG));
    Vad->u4.Banked = (PVOID)(ULONG_PTR)0xDEADBABEDEADBABEULL;

    /* Long enough for MmSecureVirtualMemory to use u3 */
    Vad->u2.VadFlags2.LongVad = 1;

    /* Pages take their protection from their image section */
    Vad->ControlArea = ControlArea;
    Vad->u.VadFlags.VadType = VadImageMap;
    Vad->u.VadFlags.Protection = MM_EXECUTE_WRITECOPY;
    Vad->u2.VadFlags2.Inherit = (InheritDisposition == ViewShare);
    if (Section->u.Flags.NoChange)
    {
        Vad->u.VadFlags.NoChange = 1;
        Vad->u2.VadFlags2.SecNoChange = 1;
    }

    Vad->FirstPrototypePte = Segment->PrototypePte;
    Vad->LastContiguousPte = &Segment->PrototypePte[Segment->TotalNumberOfPtes - 1];

    Status = PsChargeProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Vad, 'ldaV');
        MiDereferenceControlArea(ControlArea, TRUE);
        return Status;
    }

    /* An address from the caller is taken as it is, otherwise the image base comes first */
    StartAddress = *BaseAddress ? ALIGN_DOWN_BY((ULONG_PTR)*BaseAddress, MM_VIRTMEM_GRANULARITY) :
                                  (ULONG_PTR)Segment->BasedAddress;

    Status = STATUS_CONFLICTING_ADDRESSES;
    if ((StartAddress != 0) &&
        (StartAddress <= (ULONG_PTR)MM_HIGHEST_VAD_ADDRESS) &&
        (((ULONG_PTR)MM_HIGHEST_VAD_ADDRESS - StartAddress) >= (ImageSize - 1)))
    {
        Status = MiInsertVadEx((PMMVAD)Vad,
                               &StartAddress,
                               ImageSize,
                               MAXULONG_PTR >> ZeroBits,
                               MM_VIRTMEM_GRANULARITY,
                               AllocationType);
    }

    /* Without an address from the caller the image goes wherever there is room */
    if (!NT_SUCCESS(Status) && !*BaseAddress)
    {
        StartAddress = 0;
        Status = MiInsertVadEx((PMMVAD)Vad,
                               &StartAddress,
                               ImageSize,
                               MAXULONG_PTR >> ZeroBits,
                               MM_VIRTMEM_GRANULARITY,
                               AllocationType);
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Vad, 'ldaV');
        PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
        MiDereferenceControlArea(ControlArea, TRUE);
        return Status;
    }

    *BaseAddress = (PVOID)StartAddress;
    *ViewSize = ImageSize;

    /* Code for another processor still maps, but the loader learns it cannot run here */
    ImageInformation = Segment->u2.ImageInformation;
    if (ImageInformation && ImageInformation->ImageContainsCode &&
        (ImageInformation->Machine < SharedUserData->ImageNumberLow ||
         ImageInformation->Machine > SharedUserData->ImageNumberHigh))
    {
        return STATUS_IMAGE_MACHINE_TYPE_MISMATCH;
    }

    return (StartAddress == (ULONG_PTR)Segment->BasedAddress) ? STATUS_SUCCESS : STATUS_IMAGE_NOT_AT_BASE;
}

/**
 * @brief Maps a view of physical memory into the current process.
 *
 * @param[in] Process
 * Current process.
 *
 * @param[in,out] BaseAddress
 * Address wanted or NULL, receives where the view starts.
 *
 * @param[in,out] SectionOffset
 * Physical address of the view, receives it rounded down to a page.
 *
 * @param[in,out] ViewSize
 * Bytes to map, receives the page aligned size.
 *
 * @param[in] ProtectionMask
 * Protection of the view, its caching bits apply to device memory.
 *
 * @param[in] ZeroBits
 * High address bits that must be clear.
 *
 * @param[in] AllocationType
 * MEM_TOP_DOWN picks the highest free address.
 *
 * @remarks The pages are mapped right away and not referenced. The view keeps
 * the same offset into a 64K region as the physical address has.
 */
static
NTSTATUS
MiMapViewOfPhysicalSection(
    _In_ PEPROCESS Process,
    _Inout_ PVOID *BaseAddress,
    _Inout_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_ ULONG ProtectionMask,
    _In_ ULONG_PTR ZeroBits,
    _In_ ULONG AllocationType)
{
    PETHREAD Thread = PsGetCurrentThread();
    MI_PFN_CACHE_ATTRIBUTE IoCacheAttribute, CacheAttribute;
    ULONG_PTR StartingAddress, EndingAddress, Address, RegionOffset, HighestAddress;
    TABLE_SEARCH_RESULT Result;
    PMMADDRESS_NODE Parent;
    PFN_NUMBER PageFrameIndex;
    PMMPTE PointerPte;
    PMMPDE PointerPde;
    MMPTE TempPte;
    PMMVAD_LONG Vad;
    PMMPFN Pfn1;
    NTSTATUS Status;
    KIRQL OldIrql;
    SIZE_T Size;

    ASSERT(Process == PsGetCurrentProcess());

    if (AllocationType & (MEM_RESERVE | MEM_LARGE_PAGES))
        return STATUS_INVALID_PARAMETER_9;

    /* Device memory cannot be guarded, copied on write or made inaccessible */
    if (((ProtectionMask & MM_PROTECT_SPECIAL) == MM_GUARDPAGE) ||
        ((ProtectionMask & MM_WRITECOPY) == MM_WRITECOPY) ||
        (ProtectionMask == MM_NOACCESS))
    {
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    if ((ProtectionMask & MM_PROTECT_SPECIAL) == MM_WRITECOMBINE)
        IoCacheAttribute = MiPlatformCacheAttributes[TRUE][MmWriteCombined];
    else if ((ProtectionMask & MM_PROTECT_SPECIAL) == MM_NOCACHE)
        IoCacheAttribute = MiPlatformCacheAttributes[TRUE][MmNonCached];
    else
        IoCacheAttribute = MiPlatformCacheAttributes[TRUE][MmCached];

    Size = ALIGN_UP_BY(*ViewSize + (SectionOffset->LowPart & (PAGE_SIZE - 1)), PAGE_SIZE);
    if (Size == 0)
        return STATUS_INVALID_VIEW_SIZE;

    SectionOffset->LowPart &= ~(PAGE_SIZE - 1);
    PageFrameIndex = (PFN_NUMBER)(SectionOffset->QuadPart >> PAGE_SHIFT);
    RegionOffset = SectionOffset->LowPart & (MM_VIRTMEM_GRANULARITY - 1);
    HighestAddress = min((ULONG_PTR)MM_HIGHEST_VAD_ADDRESS, MAXULONG_PTR >> ZeroBits);

    Status = PsChargeProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
    if (!NT_SUCCESS(Status))
        return Status;

    Vad = ExAllocatePoolZero(NonPagedPool, sizeof(MMVAD_LONG), 'ldaV');
    if (!Vad)
    {
        PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Vad->u.VadFlags.VadType = VadDevicePhysicalMemory;
    Vad->u.VadFlags.Protection = ProtectionMask;
    Vad->u2.VadFlags2.LongVad = 1;

    MmLockAddressSpace(&Process->Vm);
    if (Process->VmDeleted)
    {
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto Fail;
    }

    if (*BaseAddress)
    {
        StartingAddress = ALIGN_DOWN_BY((ULONG_PTR)*BaseAddress, MM_VIRTMEM_GRANULARITY) + RegionOffset;
        EndingAddress = StartingAddress + Size - 1;
        if ((StartingAddress < MM_VIRTMEM_GRANULARITY) ||
            (EndingAddress < StartingAddress) ||
            (EndingAddress > HighestAddress) ||
            (MiCheckForConflictingNode(StartingAddress >> PAGE_SHIFT,
                                       EndingAddress >> PAGE_SHIFT,
                                       &Process->VadRoot,
                                       &Parent) == TableFoundNode))
        {
            Status = STATUS_CONFLICTING_ADDRESSES;
            goto Fail;
        }
    }
    else
    {
        if ((AllocationType & MEM_TOP_DOWN) || Process->VmTopDown)
        {
            Result = MiFindEmptyAddressRangeDownTree(Size + RegionOffset,
                                                     HighestAddress,
                                                     MM_VIRTMEM_GRANULARITY,
                                                     &Process->VadRoot,
                                                     &StartingAddress,
                                                     &Parent);
        }
        else
        {
            Result = MiFindEmptyAddressRangeInTree(Size + RegionOffset,
                                                   MM_VIRTMEM_GRANULARITY,
                                                   &Process->VadRoot,
                                                   &Parent,
                                                   &StartingAddress);
        }

        StartingAddress += RegionOffset;
        EndingAddress = StartingAddress + Size - 1;
        if ((Result == TableFoundNode) || (EndingAddress > HighestAddress))
        {
            Status = STATUS_NO_MEMORY;
            goto Fail;
        }
    }

    Vad->StartingVpn = StartingAddress >> PAGE_SHIFT;
    Vad->EndingVpn = EndingAddress >> PAGE_SHIFT;

    MiLockProcessWorkingSetUnsafe(Process, Thread);
    MiInsertVad((PMMVAD)Vad, &Process->VadRoot);

    for (Address = StartingAddress; Address < EndingAddress; Address += PAGE_SIZE, PageFrameIndex++)
    {
        PointerPde = MiAddressToPde(Address);
        PointerPte = MiAddressToPte(Address);
        MiMakePdeExistAndMakeValid(PointerPde, Process, MM_NOIRQL);
        ASSERT(PointerPte->u.Long == 0);
        MiIncrementPageTableReferences((PVOID)Address);

        MI_MAKE_HARDWARE_PTE_USER(&TempPte, PointerPte, ProtectionMask & ~MM_PROTECT_SPECIAL, PageFrameIndex);

        /* RAM keeps the caching its other mappings use, device memory gets what the view asks for */
        Pfn1 = MiGetPfnEntry(PageFrameIndex);
        CacheAttribute = IoCacheAttribute;
        if (Pfn1 && (Pfn1->u3.e1.CacheAttribute != MiNotMapped))
            CacheAttribute = (MI_PFN_CACHE_ATTRIBUTE)Pfn1->u3.e1.CacheAttribute;

        if (CacheAttribute == MiNonCached)
            MI_MAKE_PTE_NON_CACHED(&TempPte);
        else if (CacheAttribute == MiWriteCombined)
            MI_MAKE_PTE_WRITE_COMBINE(&TempPte);

        MI_WRITE_VALID_PTE(PointerPte, TempPte);

        /* The page table holds one more valid PTE */
        OldIrql = MiAcquirePfnLock();
        MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber)->u2.ShareCount++;
        MiReleasePfnLock(OldIrql);
    }

    MiUnlockProcessWorkingSetUnsafe(Process, Thread);

    Process->VirtualSize += Size;
    MmUnlockAddressSpace(&Process->Vm);

    *BaseAddress = (PVOID)StartingAddress;
    *ViewSize = Size;
    return STATUS_SUCCESS;

Fail:
    MmUnlockAddressSpace(&Process->Vm);
    ExFreePoolWithTag(Vad, 'ldaV');
    PsReturnProcessNonPagedPoolQuota(Process, sizeof(MMVAD_LONG));
    return Status;
}

/**
 * @brief Sizes a data section of a file and references the segment describing it.
 *
 * @param[in] File
 * File to map.
 *
 * @param[out] Segment
 * Receives the segment, with one more section reference on its control area.
 *
 * @param[in] MaximumSize
 * Size asked for, 0 to use the file size.
 *
 * @param[in] SectionPageProtection
 * Protection of the section.
 *
 * @param[out] SectionSize
 * Receives the size the section gets.
 *
 * @param[in] IgnoreFileSizing
 * TRUE for the cache manager, which keeps the file size in step itself.
 */
static
NTSTATUS
MiCreateDataFileMap(
    _In_ PFILE_OBJECT File,
    _Out_ PSEGMENT *Segment,
    _In_ PLARGE_INTEGER MaximumSize,
    _In_ ULONG SectionPageProtection,
    _Out_ PLARGE_INTEGER SectionSize,
    _In_ BOOLEAN IgnoreFileSizing)
{
    PCONTROL_AREA ControlArea;
    LARGE_INTEGER FileSize;
    NTSTATUS Status;

    if (MaximumSize->QuadPart < 0)
        return STATUS_INVALID_PARAMETER_4;

    if (IgnoreFileSizing)
    {
        FileSize = *MaximumSize;
    }
    else
    {
        Status = FsRtlGetFileSize(File, &FileSize);
        if (Status == STATUS_FILE_IS_A_DIRECTORY)
            return STATUS_INVALID_FILE_FOR_SECTION;
        if (!NT_SUCCESS(Status))
            return Status;

        if ((FileSize.QuadPart == 0) && (MaximumSize->QuadPart == 0))
            return STATUS_MAPPED_FILE_SIZE_ZERO;

        if (MaximumSize->QuadPart > FileSize.QuadPart)
        {
            /* Only a writable section can make its file grow */
            if (!(SectionPageProtection & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
                return STATUS_SECTION_TOO_BIG;

            FileSize = *MaximumSize;
            Status = IoSetInformation(File,
                                      FileEndOfFileInformation,
                                      sizeof(LARGE_INTEGER),
                                      &FileSize);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }

    Status = MiReferenceDataFileMap(File, FileSize.QuadPart, !IgnoreFileSizing, &ControlArea);
    if (!NT_SUCCESS(Status))
        return Status;

    *Segment = ControlArea->Segment;
    SectionSize->QuadPart = MaximumSize->QuadPart ? MaximumSize->QuadPart : FileSize.QuadPart;
    return STATUS_SUCCESS;
}

/**
 * @brief Creates the segment and control area of a section backed by a paging file.
 *
 * @param[out] Segment
 * Receives the new segment.
 *
 * @param[in] MaximumSize
 * Size of the section in bytes.
 *
 * @param[in] ProtectionMask
 * Protection of the section.
 *
 * @param[in] AllocationAttributes
 * SEC_* flags of the section.
 *
 * @remarks A committed section holds every prototype PTE in its segment. A reserved one
 * larger than a chunk starts without any, each chunk gets them when a page in it is committed.
 */
static
NTSTATUS
MiCreatePagingFileMap(
    _Out_ PSEGMENT *Segment,
    _In_ ULONG64 MaximumSize,
    _In_ ULONG ProtectionMask,
    _In_ ULONG AllocationAttributes)
{
    ULONGLONG SizeLimit;
    PFN_COUNT PteCount, ChunkCount, Chunk;
    PMMPTE PointerPte;
    MMPTE TempPte;
    PCONTROL_AREA ControlArea;
    PSEGMENT NewSegment;
    PSUBSECTION Subsection;
    BOOLEAN Committed, Chunked;
    PAGED_CODE();

    /* No large pages in ARM3 yet */
    ASSERT((AllocationAttributes & SEC_LARGE_PAGES) == 0);

    /* Pagefile-backed sections need a known size */
    if (MaximumSize == 0)
        return STATUS_INVALID_PARAMETER_4;

    /* The page count is kept in 32 bits */
    if (MaximumSize > ((ULONG64)MAXULONG << PAGE_SHIFT))
        return STATUS_SECTION_TOO_BIG;

    /* Calculate how many Prototype PTEs will be needed */
    PteCount = (PFN_COUNT)((MaximumSize + PAGE_SIZE - 1) >> PAGE_SHIFT);

    Committed = (BOOLEAN)((AllocationAttributes & SEC_COMMIT) != 0);
    Chunked = (BOOLEAN)(!Committed && (PteCount > MI_PAGEFILE_CHUNK_PTES));
    ChunkCount = Chunked ? (PFN_COUNT)(((ULONG64)PteCount + MI_PAGEFILE_CHUNK_PTES - 1) / MI_PAGEFILE_CHUNK_PTES) : 1;

    /* Prototype PTEs held in the segment must fit in paged pool */
    if (!Chunked)
    {
        SizeLimit = MmSizeOfPagedPoolInBytes - sizeof(SEGMENT);
        SizeLimit /= sizeof(MMPTE);
        SizeLimit <<= PAGE_SHIFT;

        if (MaximumSize > SizeLimit)
            return STATUS_SECTION_TOO_BIG;
    }

    /* For commited memory, we must have a valid protection mask */
    if (Committed) ASSERT(ProtectionMask != 0);

    /* Pages of this section live in a paging file, they are charged up front */
    if (Committed && !MiChargeCommitment(PteCount))
    {
        return STATUS_COMMITMENT_LIMIT;
    }

    /*
     * Committed 64K page sections must be whole 64K units. The pages are
     * still handed out one at a time, so the flag only shapes the size.
     */
    if (Committed &&
        (AllocationAttributes & SEC_64K_PAGES) &&
        (PteCount % (_64K / PAGE_SIZE)))
    {
        MiReturnCommitment(PteCount);
        return STATUS_INVALID_PARAMETER_4;
    }

    /* A single subsection keeps its Prototype PTEs in the segment, in paged pool */
    NewSegment = ExAllocatePoolWithTag(PagedPool,
                                       Chunked ? sizeof(SEGMENT) :
                                                 sizeof(SEGMENT) + sizeof(MMPTE) * ((SIZE_T)PteCount - 1),
                                       'tSmM');
    if (!NewSegment)
    {
        if (Committed) MiReturnCommitment(PteCount);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Now allocate the control area, the subsections follow it */
    ControlArea = ExAllocatePoolWithTag(NonPagedPool,
                                        sizeof(CONTROL_AREA) + sizeof(SUBSECTION) * (SIZE_T)ChunkCount,
                                        'tCmM');
    if (!ControlArea)
    {
        ExFreePoolWithTag(NewSegment, 'tSmM');
        if (Committed) MiReturnCommitment(PteCount);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Segment = NewSegment;

    /* And zero it out, filling the basic segment pointer and reference fields */
    RtlZeroMemory(ControlArea, sizeof(CONTROL_AREA) + sizeof(SUBSECTION) * (SIZE_T)ChunkCount);
    ControlArea->Segment = NewSegment;
    ControlArea->NumberOfSectionReferences = 1;
    ControlArea->NumberOfUserReferences = 1;

    /* Convert allocation attributes to control area flags */
    if (AllocationAttributes & SEC_BASED) ControlArea->u.Flags.Based = 1;
    if (AllocationAttributes & SEC_RESERVE) ControlArea->u.Flags.Reserve = 1;
    if (Committed) ControlArea->u.Flags.Commit = 1;

    /* We just allocated it */
    ControlArea->u.Flags.BeingCreated = 1;

    /* Each subsection covers a run of pages and points back to the CA */
    Subsection = (PSUBSECTION)(ControlArea + 1);
    for (Chunk = 0; Chunk < ChunkCount; Chunk++)
    {
        Subsection[Chunk].ControlArea = ControlArea;
        Subsection[Chunk].u.SubsectionFlags.Protection = ProtectionMask;

        if (Chunked)
        {
            Subsection[Chunk].StartingSector = Chunk * MI_PAGEFILE_CHUNK_PTES;
            Subsection[Chunk].PtesInSubsection = min(MI_PAGEFILE_CHUNK_PTES,
                                                     PteCount - Subsection[Chunk].StartingSector);
        }
        else
        {
            Subsection[Chunk].PtesInSubsection = PteCount;
        }

        if ((Chunk + 1) < ChunkCount)
            Subsection[Chunk].NextSubsection = &Subsection[Chunk + 1];
    }

    /* Zero out the segment, and link it with the control area */
    RtlZeroMemory(NewSegment, sizeof(SEGMENT));
    NewSegment->ControlArea = ControlArea;

    /* Save some extra accounting data for the segment as well */
    NewSegment->u1.CommitJob = PsGetCurrentProcess()->Job;
    if (NewSegment->u1.CommitJob)
    {
        if (Committed && !PspChargeJobSharedCommit(NewSegment->u1.CommitJob, PteCount))
        {
            MiReturnCommitment(PteCount);
            ExFreePoolWithTag(ControlArea, 'tCmM');
            ExFreePoolWithTag(NewSegment, 'tSmM');
            *Segment = NULL;
            return STATUS_COMMITMENT_LIMIT;
        }
        ObReferenceObject(NewSegment->u1.CommitJob);
    }
    NewSegment->SizeOfSegment = ((ULONGLONG)PteCount) * PAGE_SIZE;
    NewSegment->TotalNumberOfPtes = PteCount;
    NewSegment->NonExtendedPtes = PteCount;

    /* The template PTE itself for the segment should also have the mask set */
    NewSegment->SegmentPteTemplate.u.Soft.Protection = ProtectionMask;

    /* Chunks get their Prototype PTEs once something in them is committed */
    if (Chunked)
        return STATUS_SUCCESS;

    /* The subsection's base address is the first Prototype PTE in the segment */
    PointerPte = &NewSegment->ThePtes[0];
    NewSegment->PrototypePte = PointerPte;
    Subsection->SubsectionBase = PointerPte;

    /* Start with an empty PTE, unless this is a commit operation */
    TempPte.u.Long = 0;
    if (Committed)
    {
        /* In which case, write down the protection mask in the Prototype PTEs */
        TempPte.u.Soft.Protection = ProtectionMask;

        /* For accounting, also mark these pages as being committed */
        NewSegment->NumberOfCommittedPages = PteCount;
    }

    /* Write out the prototype PTEs, for now they're simply demand zero */
#ifdef _WIN64
    RtlFillMemoryUlonglong(PointerPte, (SIZE_T)PteCount * sizeof(MMPTE), TempPte.u.Long);
#else
    RtlFillMemoryUlong(PointerPte, (SIZE_T)PteCount * sizeof(MMPTE), TempPte.u.Long);
#endif
    return STATUS_SUCCESS;
}

PFILE_OBJECT
NTAPI
MmGetFileObjectForSection(IN PVOID SectionObject)
{
    PSECTION Section = SectionObject;
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(SectionObject != NULL);

    /* Return the file pointer stored in the control area */
    return Section->Segment->ControlArea->FilePointer;
}

static
PFILE_OBJECT
MiGetFileObjectForVad(
    _In_ PMMVAD Vad)
{
    PCONTROL_AREA ControlArea;

    /* Make sure it's not a VM VAD */
    if (Vad->u.VadFlags.PrivateMemory == 1)
    {
        DPRINT1("VAD is not a section\n");
        return NULL;
    }

    /* Get the control area */
    ControlArea = Vad->ControlArea;
    if ((ControlArea == NULL) || !ControlArea->FilePointer)
    {
        DPRINT1("Address is not a section\n");
        return NULL;
    }

    /* Return the file object */
    return ControlArea->FilePointer;
}

/**
 * @brief Copies the image information of the section a process was created from.
 */
VOID
NTAPI
MmGetProcessImageInformation(
    _In_ PEPROCESS Process,
    _Out_ PSECTION_IMAGE_INFORMATION ImageInformation)
{
    PSECTION SectionObject = Process->SectionObject;

    if ((SectionObject == NULL) || (SectionObject->u.Flags.Image == 0))
    {
        RtlZeroMemory(ImageInformation, sizeof(*ImageInformation));
        return;
    }

    *ImageInformation = *SectionObject->Segment->u2.ImageInformation;
}

VOID
NTAPI
MmGetImageInformation (OUT PSECTION_IMAGE_INFORMATION ImageInformation)
{
    ASSERT(PsGetCurrentProcess()->SectionObject != NULL);
    MmGetProcessImageInformation(PsGetCurrentProcess(), ImageInformation);
}

static
NTSTATUS
MmGetFileNameForFileObject(IN PFILE_OBJECT FileObject,
                           OUT POBJECT_NAME_INFORMATION *ModuleName)
{
    POBJECT_NAME_INFORMATION ObjectNameInfo;
    NTSTATUS Status;
    ULONG ReturnLength;

    /* Allocate memory for our structure */
    ObjectNameInfo = ExAllocatePoolWithTag(PagedPool, 1024, TAG_MM);
    if (!ObjectNameInfo) return STATUS_NO_MEMORY;

    /* Query the name */
    Status = ObQueryNameString(FileObject,
                               ObjectNameInfo,
                               1024,
                               &ReturnLength);
    if (!NT_SUCCESS(Status))
    {
        /* Failed, free memory */
        DPRINT1("Name query failed\n");
        ExFreePoolWithTag(ObjectNameInfo, TAG_MM);
        *ModuleName = NULL;
        return Status;
    }

    /* Success */
    *ModuleName = ObjectNameInfo;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
MmGetFileNameForSection(IN PVOID Section,
                        OUT POBJECT_NAME_INFORMATION *ModuleName)
{
    PFILE_OBJECT FileObject;
    PSECTION SectionObject = Section;

    /* Make sure it's an image section */
    if (SectionObject->u.Flags.Image == 0)
    {
        /* It's not, fail */
        DPRINT1("Not an image section\n");
        return STATUS_SECTION_NOT_IMAGE;
    }

    /* Get the file object */
    FileObject = MmGetFileObjectForSection(Section);
    return MmGetFileNameForFileObject(FileObject, ModuleName);
}

NTSTATUS
NTAPI
MmGetFileNameForAddress(IN PVOID Address,
                        OUT PUNICODE_STRING ModuleName)
{
    POBJECT_NAME_INFORMATION ModuleNameInformation;
    PVOID AddressSpace;
    NTSTATUS Status;
    PMMVAD Vad;
    PFILE_OBJECT FileObject = NULL;

    /* Lock address space */
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);

    /* Get the VAD */
    Vad = MiLocateAddress(Address);
    if (Vad == NULL)
    {
        /* Fail, the address does not exist */
        DPRINT1("No VAD at address %p\n", Address);
        MmUnlockAddressSpace(AddressSpace);
        return STATUS_INVALID_ADDRESS;
    }

    /* Get the file object pointer for the VAD */
    FileObject = MiGetFileObjectForVad(Vad);
    if (FileObject == NULL)
    {
        DPRINT1("Failed to get file object for Address %p\n", Address);
        MmUnlockAddressSpace(AddressSpace);
        return STATUS_SECTION_NOT_IMAGE;
    }

    /* Reference the file object */
    ObReferenceObject(FileObject);

    /* Unlock address space */
    MmUnlockAddressSpace(AddressSpace);

    /* Get the filename of the file object */
    Status = MmGetFileNameForFileObject(FileObject, &ModuleNameInformation);

    /* Dereference the file object */
    ObDereferenceObject(FileObject);

    /* Check if we were able to get the file object name */
    if (NT_SUCCESS(Status))
    {
        /* Init modulename */
        if (!RtlCreateUnicodeString(ModuleName, ModuleNameInformation->Name.Buffer))
            Status = STATUS_INSUFFICIENT_RESOURCES;

        /* Free temp taged buffer from MmGetFileNameForFileObject() */
        ExFreePoolWithTag(ModuleNameInformation, TAG_MM);

        DPRINT("Found ModuleName %wZ by address %p\n", ModuleName, Address);
    }

   /* Return status */
   return Status;
}

NTSTATUS
NTAPI
MiQueryMemorySectionName(IN HANDLE ProcessHandle,
                         IN PVOID BaseAddress,
                         OUT PVOID MemoryInformation,
                         IN SIZE_T MemoryInformationLength,
                         OUT PSIZE_T ReturnLength)
{
    PEPROCESS Process;
    NTSTATUS Status;
    UNICODE_STRING ModuleFileName;
    PMEMORY_SECTION_NAME SectionName = NULL;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_QUERY_INFORMATION,
                                       NULL,
                                       PreviousMode,
                                       (PVOID*)(&Process),
                                       NULL);

    if (!NT_SUCCESS(Status))
    {
        DPRINT("MiQueryMemorySectionName: ObReferenceObjectByHandle returned %x\n",Status);
        return Status;
    }

    Status = MmGetFileNameForAddress(BaseAddress, &ModuleFileName);

    if (NT_SUCCESS(Status))
    {
        SectionName = MemoryInformation;
        if (PreviousMode != KernelMode)
        {
            _SEH2_TRY
            {
                RtlInitEmptyUnicodeString(&SectionName->SectionFileName,
                                          (PWSTR)(SectionName + 1),
                                          MemoryInformationLength - sizeof(MEMORY_SECTION_NAME));
                RtlCopyUnicodeString(&SectionName->SectionFileName, &ModuleFileName);

                if (ReturnLength) *ReturnLength = ModuleFileName.Length + sizeof(MEMORY_SECTION_NAME);

            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
        }
        else
        {
            RtlInitEmptyUnicodeString(&SectionName->SectionFileName,
                                      (PWSTR)(SectionName + 1),
                                      MemoryInformationLength - sizeof(MEMORY_SECTION_NAME));
            RtlCopyUnicodeString(&SectionName->SectionFileName, &ModuleFileName);

            if (ReturnLength) *ReturnLength = ModuleFileName.Length + sizeof(MEMORY_SECTION_NAME);

        }

        RtlFreeUnicodeString(&ModuleFileName);
    }
    ObDereferenceObject(Process);
    return Status;
}

VOID
NTAPI
MiFlushTbAndCapture(IN PMMVAD FoundVad,
                    IN PMMPTE PointerPte,
                    IN ULONG ProtectionMask,
                    IN PMMPFN Pfn1,
                    IN BOOLEAN UpdateDirty)
{
    MMPTE TempPte, PreviousPte;
    KIRQL OldIrql;
    BOOLEAN RebuildPte = FALSE;

    //
    // User for sanity checking later on
    //
    PreviousPte = *PointerPte;

    //
    // Build the PTE and acquire the PFN lock
    //
    MI_MAKE_HARDWARE_PTE_USER(&TempPte,
                              PointerPte,
                              ProtectionMask,
                              PreviousPte.u.Hard.PageFrameNumber);
    OldIrql = MiAcquirePfnLock();

    //
    // We don't support I/O mappings in this path yet
    //
    ASSERT(Pfn1 != NULL);
    ASSERT(Pfn1->u3.e1.CacheAttribute != MiWriteCombined);

    //
    // Make sure new protection mask doesn't get in conflict and fix it if it does
    //
    if (Pfn1->u3.e1.CacheAttribute == MiCached)
    {
        //
        // This is a cached PFN
        //
        if (ProtectionMask & (MM_NOCACHE | MM_NOACCESS))
        {
            RebuildPte = TRUE;
            ProtectionMask &= ~(MM_NOCACHE | MM_NOACCESS);
        }
    }
    else if (Pfn1->u3.e1.CacheAttribute == MiNonCached)
    {
        //
        // This is a non-cached PFN
        //
        if ((ProtectionMask & (MM_NOCACHE | MM_NOACCESS)) != MM_NOCACHE)
        {
            RebuildPte = TRUE;
            ProtectionMask &= ~MM_NOACCESS;
            ProtectionMask |= MM_NOCACHE;
        }
    }

    if (RebuildPte)
    {
        MI_MAKE_HARDWARE_PTE_USER(&TempPte,
                                  PointerPte,
                                  ProtectionMask,
                                  PreviousPte.u.Hard.PageFrameNumber);
    }

    //
    // Write the new PTE, making sure we are only changing the bits
    //
    MI_UPDATE_VALID_PTE(PointerPte, TempPte);

    //
    // Flush the TLB
    //
    ASSERT(PreviousPte.u.Hard.Valid == 1);
#ifdef CONFIG_SMP
    KeFlushEntireTb(TRUE, TRUE);
#else
    KeFlushCurrentTb();
#endif
    ASSERT(PreviousPte.u.Hard.Valid == 1);

    /* The rebuilt PTE is clean, keep a write that already happened */
    if (UpdateDirty && MI_IS_PAGE_DIRTY(&PreviousPte))
    {
        Pfn1->u3.e1.Modified = 1;
    }

    //
    // Not supported in ARM3
    //
    ASSERT(FoundVad->u.VadFlags.VadType != VadWriteWatch);

    //
    // Release the PFN lock, we are done
    //
    MiReleasePfnLock(OldIrql);
}

static
VOID
MiRemoveMappedPtes(IN PVOID BaseAddress,
                   IN ULONG NumberOfPtes,
                   IN PCONTROL_AREA ControlArea,
                   IN PMMSUPPORT Ws,
                   IN BOOLEAN UserReference)
{
    PMMPTE PointerPte;
    PMMPDE PointerPde, SystemMapPde;
    PMMPFN Pfn1, Pfn2;
    MMPTE PteContents;
#ifdef _M_AMD64
    PMMPTE ValidPte = NULL;
    BOOLEAN Multiple = FALSE;
#endif
    KIRQL OldIrql;
    DPRINT("Removing mapped view at: 0x%p\n", BaseAddress);

    ASSERT(Ws == NULL);

    /* Get the PTE and loop each one */
    PointerPte = MiAddressToPte(BaseAddress);
    while (NumberOfPtes)
    {
        /* Check if the PTE is already valid */
        PteContents = *PointerPte;
        if (PteContents.u.Hard.Valid == 1)
        {
#ifdef _M_AMD64
            Multiple = (ValidPte != NULL);
            ValidPte = PointerPte;
#endif
            /* Get the PFN entry */
            Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(&PteContents));

            /* Get the PTE */
            PointerPde = MiPteToPde(PointerPte);

            /* Lock the PFN database */
            OldIrql = MiAcquirePfnLock();

            /* Mark the page as modified accordingly */
            if (MI_IS_PAGE_DIRTY(&PteContents))
                Pfn1->u3.e1.Modified = 1;

            /* Was the PDE invalid */
            if (PointerPde->u.Long == 0)
            {
#if (_MI_PAGING_LEVELS == 2)
                /* Find the system double-mapped PDE that describes this mapping */
                SystemMapPde = &MmSystemPagePtes[((ULONG_PTR)PointerPde & (SYSTEM_PD_SIZE - 1)) / sizeof(MMPTE)];

                /* Make it valid */
                ASSERT(SystemMapPde->u.Hard.Valid == 1);
                MI_WRITE_VALID_PDE(PointerPde, *SystemMapPde);
#else
                DBG_UNREFERENCED_LOCAL_VARIABLE(SystemMapPde);
                ASSERT(FALSE);
#endif
            }

            /* Dereference the PDE and the PTE */
            Pfn2 = MiGetPfnEntry(PFN_FROM_PTE(PointerPde));
            MiDecrementShareCount(Pfn2, PFN_FROM_PTE(PointerPde));
            DBG_UNREFERENCED_LOCAL_VARIABLE(Pfn2);
            MiDecrementShareCount(Pfn1, PFN_FROM_PTE(&PteContents));

            /* Release the PFN lock */
            MiReleasePfnLock(OldIrql);
        }
        else
        {
            /* A never touched view PTE only points at its prototype, nothing to undo */
            ASSERT((PteContents.u.Long == 0) || (PteContents.u.Soft.Prototype == 1));
        }

        /* Make the PTE into a zero PTE */
        PointerPte->u.Long = 0;

        /* Move to the next PTE */
        PointerPte++;
        NumberOfPtes--;
    }

    /* Prototype entries never installed a translation. */
#ifdef _M_AMD64
    if (Multiple)
        KeFlushEntireTb(TRUE, TRUE);
    else if (ValidPte)
        KeInvalidateTlbEntry(MiPteToAddress(ValidPte));
#else
    KeFlushEntireTb(TRUE, TRUE);
#endif

    /* Acquire the PFN lock */
    OldIrql = MiAcquirePfnLock();

    /* Decrement the accounting counters */
    if (UserReference)
        ControlArea->NumberOfUserReferences--;
    else
        ControlArea->NumberOfSystemCacheViews--;
    ControlArea->NumberOfMappedViews--;

    /* Check if we should destroy the CA and release the lock */
    MiCheckControlArea(ControlArea, OldIrql);
}

static
ULONG
MiRemoveFromSystemSpace(IN PMMSESSION Session,
                        IN PVOID Base,
                        OUT PMMVIEW RemovedView)
{
    PMMVIEW View;
    ULONG Size;
    PAGED_CODE();

    View = MiLocateSystemView(Session, Base);

    /* One less entry */
    Session->SystemSpaceHashEntries--;

    /* Extract the size and clear the entry, the caller gets what it described */
    Size = View->Entry & 0xFFFF;
    *RemovedView = *View;
    View->Entry = 0;

    return Size;
}

static
NTSTATUS
MiUnmapViewInSystemSpace(IN PMMSESSION Session,
                         IN PVOID MappedBase)
{
    ULONG Size;
    PCONTROL_AREA ControlArea;
    MMVIEW View;
    KIRQL OldIrql;
    BOOLEAN FileBacked;
    PAGED_CODE();

    /* Remove this mapping */
    KeAcquireGuardedMutex(Session->SystemSpaceViewLockPointer);
    Size = MiRemoveFromSystemSpace(Session, MappedBase, &View);
    ControlArea = View.ControlArea;

    /* Clear the bits for this mapping */
    RtlClearBits(Session->SystemSpaceBitMap,
                 (ULONG)(((ULONG_PTR)MappedBase - (ULONG_PTR)Session->SystemSpaceViewStart) >> 16),
                 Size);

    /* Convert the size from a bit size into the actual size */
    Size = Size * (_64K >> PAGE_SHIFT);

    /*
     * A file section losing its last view is deleted once the view lock is released.
     * A paging file section can be freed by its last view, so it is not touched after that.
     */
    FileBacked = (ControlArea->FilePointer != NULL);
    if (FileBacked)
    {
        OldIrql = MiAcquirePfnLock();
        MiReferenceDataFileMapForIoUnsafe(ControlArea);
        MiReleasePfnLock(OldIrql);
    }

    /* Remove the PTEs now */
    MiRemoveMappedPtes(MappedBase, Size, ControlArea, NULL, View.UserReference);

    /* The prototype PTEs the view used may go once nothing else holds them */
    if (FileBacked && (View.FilledPages != 0))
        MiDereferenceDataFileView(ControlArea, View.StartingPage, View.FilledPages);

    KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);

    if (FileBacked)
        MiDereferenceDataFileMapForIo(ControlArea);

    /* Return success */
    return STATUS_SUCCESS;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief Creates the \Device\PhysicalMemory section.
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
MmCreatePhysicalMemorySection(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\PhysicalMemory");
    OBJECT_ATTRIBUTES ObjectAttributes;
    PCONTROL_AREA ControlArea;
    PSEGMENT Segment;
    PSECTION Section;
    NTSTATUS Status;
    HANDLE Handle;

    ControlArea = ExAllocatePoolZero(NonPagedPool, sizeof(CONTROL_AREA) + sizeof(SUBSECTION), 'hPmM');
    Segment = ExAllocatePoolZero(NonPagedPool, sizeof(SEGMENT), 'hPmM');
    if (!ControlArea || !Segment)
    {
        if (ControlArea) ExFreePoolWithTag(ControlArea, 'hPmM');
        if (Segment) ExFreePoolWithTag(Segment, 'hPmM');
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Views map the pages directly, there are no prototype PTEs */
    ControlArea->Segment = Segment;
    ControlArea->NumberOfSectionReferences = 1;
    ControlArea->u.Flags.PhysicalMemory = 1;
    ((PSUBSECTION)(ControlArea + 1))->ControlArea = ControlArea;
    Segment->ControlArea = ControlArea;
    Segment->SizeOfSegment = ((ULONG64)MmHighestPhysicalPage + 1) << PAGE_SHIFT;

    InitializeObjectAttributes(&ObjectAttributes,
                               &Name,
                               OBJ_PERMANENT | OBJ_KERNEL_EXCLUSIVE,
                               NULL,
                               NULL);

    Status = ObCreateObject(KernelMode,
                            MmSectionObjectType,
                            &ObjectAttributes,
                            KernelMode,
                            NULL,
                            sizeof(SECTION),
                            0,
                            0,
                            (PVOID*)&Section);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Segment, 'hPmM');
        ExFreePoolWithTag(ControlArea, 'hPmM');
        return Status;
    }

    RtlZeroMemory(Section, sizeof(SECTION));
    Section->Segment = Segment;
    Section->SizeOfSection.QuadPart = Segment->SizeOfSegment;
    Section->InitialPageProtection = PAGE_EXECUTE_READWRITE;
    Section->u.LongFlags = ControlArea->u.LongFlags;

    Status = ObInsertObject(Section, NULL, SECTION_ALL_ACCESS, 0, NULL, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    ObCloseHandle(Handle, KernelMode);
    return STATUS_SUCCESS;
}

/**
 * @brief Creates the section object type and the physical memory section.
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
MmInitSectionImplementation(VOID)
{
    OBJECT_TYPE_INITIALIZER ObjectTypeInitializer;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Section");

    ASSERT(MmSectionBasedRoot.NumberGenericTableElements == 0);
    MmSectionBasedRoot.BalancedRoot.u1.Parent = &MmSectionBasedRoot.BalancedRoot;

    RtlZeroMemory(&ObjectTypeInitializer, sizeof(ObjectTypeInitializer));
    ObjectTypeInitializer.Length = sizeof(ObjectTypeInitializer);
    ObjectTypeInitializer.DefaultPagedPoolCharge = sizeof(SECTION);
    ObjectTypeInitializer.PoolType = PagedPool;
    ObjectTypeInitializer.UseDefaultObject = TRUE;
    ObjectTypeInitializer.GenericMapping = MiSectionMapping;
    ObjectTypeInitializer.DeleteProcedure = MiDeleteARM3Section;
    ObjectTypeInitializer.ValidAccessMask = SECTION_ALL_ACCESS;
    ObjectTypeInitializer.InvalidAttributes = OBJ_OPENLINK;
    ObCreateObjectType(&Name, &ObjectTypeInitializer, NULL, &MmSectionObjectType);

    return MmCreatePhysicalMemorySection();
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmCreateSection(OUT PVOID *SectionObject,
                IN ACCESS_MASK DesiredAccess,
                IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                IN PLARGE_INTEGER InputMaximumSize,
                IN ULONG SectionPageProtection,
                IN ULONG AllocationAttributes,
                IN HANDLE FileHandle OPTIONAL,
                IN PFILE_OBJECT FileObject OPTIONAL)
{
    SECTION Section;
    PSECTION NewSection;
    PSUBSECTION Subsection;
    PSEGMENT NewSegment;
    NTSTATUS Status;
    PCONTROL_AREA ControlArea;
    ULONG ProtectionMask, Size, NonPagedCharge, PagedCharge;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    BOOLEAN FileLock = FALSE, KernelCall = FALSE;
    KIRQL OldIrql;
    PFILE_OBJECT File;
    BOOLEAN UserRefIncremented = FALSE;

    // FIXME: Implement support for large pages
    if (AllocationAttributes & SEC_LARGE_PAGES)
    {
        DPRINT1("SEC_LARGE_PAGES is not supported\n");
        return STATUS_INVALID_PARAMETER_6;
    }

    /* Strip the preferred node, which has to exist; win32k passes node 1 */
    if ((AllocationAttributes & MI_SECTION_NODE_MASK) > KeNumberNodes)
        return STATUS_INVALID_PARAMETER_6;

    AllocationAttributes &= ~MI_SECTION_NODE_MASK;

    /* The handle can name the partition that owns the pages, and there is only the system one */
    if (AllocationAttributes & SEC_PARTITION_OWNER_HANDLE)
    {
        if (FileObject || (AllocationAttributes & SEC_IMAGE))
            return STATUS_INVALID_PARAMETER_6;

        AllocationAttributes &= ~SEC_PARTITION_OWNER_HANDLE;
        FileHandle = NULL;
    }

    /* Make the same sanity checks that the Nt interface should've validated */
    ASSERT((AllocationAttributes & ~(SEC_COMMIT | SEC_RESERVE | SEC_BASED |
                                     SEC_LARGE_PAGES | SEC_IMAGE | SEC_NOCACHE |
                                     SEC_WRITECOMBINE | SEC_64K_PAGES |
                                     SEC_NO_CHANGE)) == 0);
    ASSERT((AllocationAttributes & (SEC_COMMIT | SEC_RESERVE | SEC_IMAGE)) != 0);
    ASSERT(!((AllocationAttributes & SEC_IMAGE) &&
             (AllocationAttributes & (SEC_COMMIT | SEC_RESERVE | SEC_NOCACHE |
                                      SEC_WRITECOMBINE | SEC_NO_CHANGE))));
    ASSERT(!((AllocationAttributes & SEC_COMMIT) && (AllocationAttributes & SEC_RESERVE)));
    ASSERT(!((SectionPageProtection & PAGE_NOCACHE) ||
             (SectionPageProtection & PAGE_WRITECOMBINE) ||
             (SectionPageProtection & PAGE_GUARD) ||
             (SectionPageProtection & PAGE_NOACCESS)));

    /* Data sections carry their caching in the page protection, uncached wins over combined */
    if (!(AllocationAttributes & SEC_IMAGE))
    {
        if (AllocationAttributes & SEC_NOCACHE)
            SectionPageProtection |= PAGE_NOCACHE;
        else if (AllocationAttributes & SEC_WRITECOMBINE)
            SectionPageProtection |= PAGE_WRITECOMBINE;
    }

    /* Check to make sure the protection is correct. Nt* does this already */
    ProtectionMask = MiMakeProtectionMask(SectionPageProtection);
    if (ProtectionMask == MM_INVALID_PROTECTION)
    {
        DPRINT1("Invalid protection mask\n");
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    /* Check if this is going to be a data or image backed file section */
    if ((FileHandle) || (FileObject))
    {
        /* These cannot be mapped with large or 64K pages */
        if (AllocationAttributes & (SEC_LARGE_PAGES | SEC_64K_PAGES))
            return STATUS_INVALID_PARAMETER_6;

        if (FileObject)
        {
            /* Without a handle the caller, like the cache manager, sizes the file itself */
            File = FileObject;
            ObReferenceObject(File);
            KernelCall = (FileHandle == NULL);
        }
        else
        {
            /* Reference the file handle to get the object */
            Status = ObReferenceObjectByHandle(FileHandle,
                                               MmMakeFileAccess[ProtectionMask & MM_PROTECT_ACCESS],
                                               IoFileObjectType,
                                               PreviousMode,
                                               (PVOID*)&File,
                                               NULL);
            if (!NT_SUCCESS(Status)) return Status;
        }

        /* Make sure Cc has been doing its job */
        if (!File->SectionObjectPointer)
        {
            /* This is not a valid file system-based file, fail */
            ObDereferenceObject(File);
            return STATUS_INVALID_FILE_FOR_SECTION;
        }

        /* Did we get only a handle? */
        if (!FileObject)
        {
            /* We got a file handle so we have to lock down the file */
            Status = FsRtlAcquireToCreateMappedSection(File, SectionPageProtection);
            if (!NT_SUCCESS(Status))
            {
                ObDereferenceObject(File);
                return Status;
            }

            FileLock = TRUE;
        }

        /* The control area of the file takes its own reference on the file */
        if (AllocationAttributes & SEC_IMAGE)
        {
            /* Image sections always count as user references */
            KernelCall = FALSE;
            Status = MiReferenceImageFileMap(File, &ControlArea);
            if (NT_SUCCESS(Status))
            {
                NewSegment = ControlArea->Segment;
                Section.SizeOfSection.QuadPart = NewSegment->SizeOfSegment;

                /* A given size may only be larger than the image for writable sections */
                if (InputMaximumSize && InputMaximumSize->QuadPart)
                {
                    if (((ULONG64)InputMaximumSize->QuadPart <= NewSegment->SizeOfSegment) ||
                        (SectionPageProtection & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
                    {
                        Section.SizeOfSection = *InputMaximumSize;
                    }
                    else
                    {
                        OldIrql = MiAcquirePfnLock();
                        ControlArea->NumberOfSectionReferences--;
                        ControlArea->NumberOfUserReferences--;
                        MiCheckControlArea(ControlArea, OldIrql);
                        Status = STATUS_SECTION_TOO_BIG;
                    }
                }
            }
        }
        else
        {
            Status = MiCreateDataFileMap(File,
                                         &NewSegment,
                                         InputMaximumSize,
                                         SectionPageProtection,
                                         &Section.SizeOfSection,
                                         KernelCall);
        }

        if (FileLock)
        {
            FsRtlReleaseFile(File);
            FileLock = FALSE;
        }

        ObDereferenceObject(File);
        if (!NT_SUCCESS(Status)) return Status;

        ControlArea = NewSegment->ControlArea;
        UserRefIncremented = TRUE;
    }
    else
    {
        /* A handle must be supplied with SEC_IMAGE, as this is the no-handle path */
        if (AllocationAttributes & SEC_IMAGE) return STATUS_INVALID_FILE_FOR_SECTION;

        /* Not yet supported */
        ASSERT((AllocationAttributes & SEC_LARGE_PAGES) == 0);

        /* So this must be a pagefile-backed section, create the mappings needed */
        Status = MiCreatePagingFileMap(&NewSegment,
                                       InputMaximumSize->QuadPart,
                                       ProtectionMask,
                                       AllocationAttributes);
        if (!NT_SUCCESS(Status)) return Status;

        /* Set the size here, and read the control area */
        Section.SizeOfSection.QuadPart = NewSegment->SizeOfSegment;
        ControlArea = NewSegment->ControlArea;

        /* MiCreatePagingFileMap increments user references */
        UserRefIncremented = TRUE;
    }

    /* Set the initial section object data */
    Section.InitialPageProtection = SectionPageProtection;

    /* The mapping created a control area and segment, save the flags */
    Section.Segment = NewSegment;
    Section.u.LongFlags = ControlArea->u.LongFlags;

    /* Check if this is a user-mode read-write non-image file mapping */
    if (!(FileObject) &&
        (SectionPageProtection & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) &&
        !(ControlArea->u.Flags.Image) &&
        (ControlArea->FilePointer))
    {
        /* Add a reference and set the flag */
        Section.u.Flags.UserWritable = TRUE;
        InterlockedIncrement((volatile LONG*)&ControlArea->WritableUserReferences);
    }

    /* Check for image mappings or page file mappings */
    if (MiIsChunkedPagefileMap(ControlArea))
    {
        /* Prototype PTEs come later with their chunks, every subsection is there already */
        PagedCharge = sizeof(SECTION) + sizeof(SEGMENT);
        Subsection = MiGetPagefileSubsection(ControlArea, NewSegment->TotalNumberOfPtes - 1);
        Size = (ULONG)(sizeof(SUBSECTION) * (Subsection - (PSUBSECTION)(ControlArea + 1) + 1));
    }
    else if ((ControlArea->u.Flags.Image) || !(ControlArea->FilePointer))
    {
        /* Charge the segment size, and allocate a subsection */
        PagedCharge = sizeof(SECTION) + NewSegment->TotalNumberOfPtes * sizeof(MMPTE);
        Size = sizeof(SUBSECTION);
    }
    else
    {
        /* Charge nothing, and allocate a mapped subsection */
        PagedCharge = 0;
        Size = sizeof(MSUBSECTION);
    }

    /* Check if this is a normal CA */
    ASSERT(ControlArea->u.Flags.GlobalOnlyPerSession == 0);
    ASSERT(ControlArea->u.Flags.Rom == 0);

    /* Charge only a CA, and the subsection is right after */
    NonPagedCharge = sizeof(CONTROL_AREA);
    Subsection = (PSUBSECTION)(ControlArea + 1);

    /* File data sections and large reserved paging file sections chain more subsections */
    NonPagedCharge += Size;

    /* Create the actual section object, with enough space for the prototype PTEs */
    Status = ObCreateObject(PreviousMode,
                            MmSectionObjectType,
                            ObjectAttributes,
                            PreviousMode,
                            NULL,
                            sizeof(SECTION),
                            PagedCharge,
                            NonPagedCharge,
                            (PVOID*)&NewSection);
    if (!NT_SUCCESS(Status))
    {
        /* Check if this is a user-mode read-write non-image file mapping */
        if (!(FileObject) &&
            (SectionPageProtection & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) &&
            !(ControlArea->u.Flags.Image) &&
            (ControlArea->FilePointer))
        {
            /* Remove a reference and check the flag */
            ASSERT(Section.u.Flags.UserWritable == 1);
            InterlockedDecrement((volatile LONG*)&ControlArea->WritableUserReferences);
        }

        /* Check if a user reference was added */
        if (UserRefIncremented)
        {
            /* Acquire the PFN lock while we change counters */
            OldIrql = MiAcquirePfnLock();

            /* Decrement the accounting counters */
            ControlArea->NumberOfSectionReferences--;
            if (!KernelCall)
            {
                ASSERT((LONG)ControlArea->NumberOfUserReferences > 0);
                ControlArea->NumberOfUserReferences--;
            }

            /* Check if we should destroy the CA and release the lock */
            MiCheckControlArea(ControlArea, OldIrql);
        }

        /* Return the failure code */
        return Status;
    }

    /* NOTE: Past this point, all failures will be handled by Ob upon ref->0 */

    /* Now copy the local section object from the stack into this new object */
    RtlCopyMemory(NewSection, &Section, sizeof(SECTION));
    NewSection->Address.StartingVpn = 0;

    /* Sections made by kernel callers do not count against truncating their file */
    NewSection->u.Flags.UserReference = !KernelCall;

    /* Is this a "based" allocation, in which all mappings are identical? */
    if (AllocationAttributes & SEC_BASED)
    {
        /* Lock the VAD tree during the search */
        KeAcquireGuardedMutex(&MmSectionBasedMutex);

        /* Is it a brand new ControArea ? */
        if (ControlArea->u.Flags.BeingCreated == 1)
        {
            ASSERT(ControlArea->u.Flags.Based == 1);
            /* Then we must find a global address, top-down */
            Status = MiFindEmptyAddressRangeDownBasedTree((SIZE_T)ControlArea->Segment->SizeOfSegment,
                                                          (ULONG_PTR)MmHighSectionBase,
                                                          _64K,
                                                          &MmSectionBasedRoot,
                                                          (ULONG_PTR*)&ControlArea->Segment->BasedAddress);

            if (!NT_SUCCESS(Status))
            {
                /* No way to find a valid range. */
                KeReleaseGuardedMutex(&MmSectionBasedMutex);
                ControlArea->u.Flags.Based = 0;
                NewSection->u.Flags.Based = 0;
                ObDereferenceObject(NewSection);
                return Status;
            }

            /* Compute the ending address and insert it into the VAD tree */
            NewSection->Address.StartingVpn = (ULONG_PTR)ControlArea->Segment->BasedAddress;
            NewSection->Address.EndingVpn = NewSection->Address.StartingVpn + NewSection->SizeOfSection.LowPart - 1;
            MiInsertBasedSection(NewSection);
        }
        else
        {
            /* FIXME : Should we deny section creation if SEC_BASED is not set ? Can we have two different section objects on the same based address ? Investigate !*/
            ASSERT(FALSE);
        }

        KeReleaseGuardedMutex(&MmSectionBasedMutex);
    }

    /* The control area is not being created anymore */
    if (ControlArea->u.Flags.BeingCreated == 1)
    {
        /* Acquire the PFN lock while we set control area flags */
        OldIrql = MiAcquirePfnLock();

        /* Take off the being created flag, and then release the lock */
        ControlArea->u.Flags.BeingCreated = 0;
        NewSection->u.Flags.BeingCreated = 0;

        MiReleasePfnLock(OldIrql);
    }

    /* Migrate the attribute into a flag */
    if (AllocationAttributes & SEC_NO_CHANGE) NewSection->u.Flags.NoChange = TRUE;

    /* If R/W access is not requested, this might eventually become a CoW mapping */
    if (!(SectionPageProtection & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
    {
        NewSection->u.Flags.CopyOnWrite = TRUE;
    }

    /* Make sure the segment and the section are the same size, or the section is smaller */
    ASSERT((ULONG64)NewSection->SizeOfSection.QuadPart <= NewSection->Segment->SizeOfSegment);

    /* Return the object and the creation status */
    *SectionObject = (PVOID)NewSection;
    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmMapViewOfSection(
    _In_ PVOID SectionObject,
    _In_ PEPROCESS Process,
    _Outptr_result_bytebuffer_(*ViewSize)
      _When_(*ViewSize != 0, _Pre_opt_valid_)
      _When_(*ViewSize == 0, _Pre_valid_)
        PVOID *BaseAddress,
    _In_ ULONG_PTR ZeroBits,
    _In_ SIZE_T CommitSize,
    _Inout_opt_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_range_(ViewShare, ViewUnmap) SECTION_INHERIT InheritDisposition,
    _In_ ULONG AllocationType,
    _In_ ULONG Protect)
{
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;
    PSECTION Section;
    PCONTROL_AREA ControlArea;
    ULONG ProtectionMask;
    NTSTATUS Status;
    ULONG64 CalculatedViewSize;
    LARGE_INTEGER ZeroOffset;

    PAGED_CODE();

    /* Image views ignore the offset, callers may leave it out */
    if (SectionOffset == NULL)
    {
        ZeroOffset.QuadPart = 0;
        SectionOffset = &ZeroOffset;
    }

    /* Check for invalid inherit disposition */
    // Let MiMapViewOfDataSection() check InheritDisposition value.

    /* Get the segment and control area */
    Section = (PSECTION)SectionObject;
    ControlArea = Section->Segment->ControlArea;

    /* Only a data or paging file view at a given address can take the place of a placeholder */
    if ((AllocationType & MEM_REPLACE_PLACEHOLDER) &&
        ((*BaseAddress == NULL) || ControlArea->u.Flags.PhysicalMemory || Section->u.Flags.Image))
    {
        DPRINT1("This view cannot replace a placeholder\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* Physical memory has no pages of its own, kernel callers may map device memory past the end of RAM */
    if (ControlArea->u.Flags.PhysicalMemory)
    {
        ProtectionMask = MiMakeProtectionMask(Protect);
        if (ProtectionMask == MM_INVALID_PROTECTION)
            return STATUS_INVALID_PAGE_PROTECTION;

        if (*ViewSize == 0)
        {
            if ((ULONG64)SectionOffset->QuadPart >= (ULONG64)Section->SizeOfSection.QuadPart)
                return STATUS_INVALID_VIEW_SIZE;

            CalculatedViewSize = Section->SizeOfSection.QuadPart - SectionOffset->QuadPart;
            if (!NT_SUCCESS(RtlULongLongToSIZET(CalculatedViewSize, ViewSize)))
                return STATUS_INVALID_VIEW_SIZE;
        }

        if (PsGetCurrentProcess() != Process)
        {
            KeStackAttachProcess(&Process->Pcb, &ApcState);
            Attached = TRUE;
        }

        Status = MiMapViewOfPhysicalSection(Process,
                                            BaseAddress,
                                            SectionOffset,
                                            ViewSize,
                                            ProtectionMask,
                                            ZeroBits,
                                            AllocationType);

        if (Attached) KeUnstackDetachProcess(&ApcState);
        return Status;
    }

    /* An image is always mapped whole, its pages carry their own protection */
    if (Section->u.Flags.Image)
    {
        if (PsGetCurrentProcess() != Process)
        {
            KeStackAttachProcess(&Process->Pcb, &ApcState);
            Attached = TRUE;
        }

        Status = MiMapViewOfImageSection(ControlArea,
                                         Process,
                                         BaseAddress,
                                         ViewSize,
                                         Section,
                                         InheritDisposition,
                                         ZeroBits,
                                         AllocationType);

        if (Attached) KeUnstackDetachProcess(&ApcState);
        return Status;
    }

    /* These flags/states are not yet supported by ARM3 */
    ASSERT(Section->u.Flags.NoCache == 0);
    ASSERT(Section->u.Flags.WriteCombined == 0);
    ASSERT(ControlArea->u.Flags.PhysicalMemory == 0);

    /*
     * A view of a file is reserved and committed at once, its pages live in the file.
     * Only a section that commits pages of its own can hold them back.
     */
    if (AllocationType & MEM_RESERVE)
    {
        if ((AllocationType & MEM_COMMIT) || !ControlArea->FilePointer)
        {
            DPRINT1("Cannot reserve this view\n");
            return STATUS_INVALID_PARAMETER_9;
        }

        AllocationType &= ~MEM_RESERVE;
    }

    /* Check if the mapping protection is compatible with the create */
    if (!MiIsProtectionCompatible(Section->InitialPageProtection, Protect))
    {
        DPRINT1("Mapping protection is incompatible\n");
        return STATUS_SECTION_PROTECTION;
    }

    /* Check if the offset and size would cause an overflow */
    if (((ULONG64)SectionOffset->QuadPart + *ViewSize) <
         (ULONG64)SectionOffset->QuadPart)
    {
        DPRINT1("Section offset overflows\n");
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* Check if the offset and size are bigger than the section itself */
    if (((ULONG64)SectionOffset->QuadPart + *ViewSize) >
         (ULONG64)Section->SizeOfSection.QuadPart)
    {
        DPRINT1("Section offset is larger than section\n");
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* Check if the caller did not specify a view size */
    if (!(*ViewSize))
    {
        /* Compute it for the caller */
        CalculatedViewSize = Section->SizeOfSection.QuadPart -
                             SectionOffset->QuadPart;

        /* Check if it's larger than 4GB or overflows into kernel-mode */
        if (!NT_SUCCESS(RtlULongLongToSIZET(CalculatedViewSize, ViewSize)) ||
            (((ULONG_PTR)MM_HIGHEST_VAD_ADDRESS - (ULONG_PTR)*BaseAddress) < CalculatedViewSize))
        {
            DPRINT1("Section view won't fit\n");
            return STATUS_INVALID_VIEW_SIZE;
        }
    }

    /* Check if the commit size is larger than the view size */
    if (CommitSize > *ViewSize)
    {
        DPRINT1("Attempting to commit more than the view itself\n");
        return STATUS_INVALID_PARAMETER_5;
    }

    /* Check if the view size is larger than the section */
    if (*ViewSize > (ULONG64)Section->SizeOfSection.QuadPart)
    {
        DPRINT1("The view is larger than the section\n");
        return STATUS_INVALID_VIEW_SIZE;
    }

    /* Compute and validate the protection mask */
    ProtectionMask = MiMakeProtectionMask(Protect);
    if (ProtectionMask == MM_INVALID_PROTECTION)
    {
        DPRINT1("The protection is invalid\n");
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    /* The pages take their caching from the section, a combined view needs a combined section */
    if ((Protect & PAGE_WRITECOMBINE) && !(Section->InitialPageProtection & PAGE_WRITECOMBINE))
    {
        DPRINT1("Cannot write combine a pagefile-backed section\n");
        return STATUS_INVALID_PARAMETER_10;
    }

    /* Start by attaching to the current process if needed */
    if (PsGetCurrentProcess() != Process)
    {
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    /* Do the actual mapping */
    Status = MiMapViewOfDataSection(ControlArea,
                                    Process,
                                    BaseAddress,
                                    SectionOffset,
                                    ViewSize,
                                    Section,
                                    InheritDisposition,
                                    ProtectionMask,
                                    CommitSize,
                                    ZeroBits,
                                    AllocationType);

    /* Detach if needed, then return status */
    if (Attached) KeUnstackDetachProcess(&ApcState);
    return Status;
}

/*
 * @unimplemented
 */
BOOLEAN
NTAPI
MmDisableModifiedWriteOfSection(IN PSECTION_OBJECT_POINTERS SectionObjectPointer)
{
   UNIMPLEMENTED;
   return FALSE;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmMapViewInSessionSpace(IN PVOID Section,
                        OUT PVOID *MappedBase,
                        IN OUT PSIZE_T ViewSize)
{
    PAGED_CODE();
    LARGE_INTEGER SectionOffset;

    /* Process must be in a session */
    if (PsGetCurrentProcess()->ProcessInSession == FALSE)
    {
        DPRINT1("Process is not in session\n");
        return STATUS_NOT_MAPPED_VIEW;
    }

    /* Use the system space API, but with the session view instead */
    ASSERT(MmIsAddressValid(MmSessionSpace) == TRUE);
    SectionOffset.QuadPart = 0;
    return MiMapViewInSystemSpace(Section,
                                  &MmSessionSpace->Session,
                                  MappedBase,
                                  ViewSize,
                                  &SectionOffset);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmUnmapViewInSessionSpace(IN PVOID MappedBase)
{
    PAGED_CODE();

    // HACK
    if (!MI_IS_SESSION_ADDRESS(MappedBase))
    {
        return MmUnmapViewInSystemSpace(MappedBase);
    }

    /* Process must be in a session */
    if (PsGetCurrentProcess()->ProcessInSession == FALSE)
    {
        DPRINT1("Proess is not in session\n");
        return STATUS_NOT_MAPPED_VIEW;
    }

    /* Use the system space API, but with the session view instead */
    ASSERT(MmIsAddressValid(MmSessionSpace) == TRUE);
    return MiUnmapViewInSystemSpace(&MmSessionSpace->Session,
                                    MappedBase);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmUnmapViewOfSection(IN PEPROCESS Process,
                     IN PVOID BaseAddress)
{
    return MiUnmapViewOfSection(Process, BaseAddress, 0, FALSE);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmUnmapViewInSystemSpace(IN PVOID MappedBase)
{
    PAGED_CODE();

    return MiUnmapViewInSystemSpace(&MmSession, MappedBase);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmMapViewInSystemSpace(IN PVOID SectionObject,
                       OUT PVOID *MappedBase,
                       IN OUT PSIZE_T ViewSize)
{
    LARGE_INTEGER SectionOffset;

    SectionOffset.QuadPart = 0;
    return MmMapViewInSystemSpaceEx(SectionObject, MappedBase, ViewSize, &SectionOffset, 0);
}

NTSTATUS
NTAPI
MmMapViewInSystemSpaceEx(
    _In_ PVOID SectionObject,
    _Outptr_result_bytebuffer_(*ViewSize) PVOID *MappedBase,
    _Inout_ PSIZE_T ViewSize,
    _Inout_ PLARGE_INTEGER SectionOffset,
    _In_ ULONG_PTR Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    PAGED_CODE();

    return MiMapViewInSystemSpace(SectionObject,
                                  &MmSession,
                                  MappedBase,
                                  ViewSize,
                                  SectionOffset);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
MmCommitSessionMappedView(IN PVOID MappedBase,
                          IN SIZE_T ViewSize)
{
    ULONG_PTR StartAddress, EndingAddress, Base;
    ULONG Hash, Count = 0, Size, QuotaCharge;
    ULONG64 FirstPage, PageCount, Page;
    PMMSESSION Session;
    PMMPTE PointerPte;
    PCONTROL_AREA ControlArea;
    PSEGMENT Segment;
    MMPTE TempPte;
    PAGED_CODE();

    /* Make sure the base isn't past the session view range */
    if ((MappedBase < MiSessionViewStart) ||
        (MappedBase >= (PVOID)((ULONG_PTR)MiSessionViewStart + MmSessionViewSize)))
    {
        DPRINT1("Base outside of valid range\n");
        return STATUS_INVALID_PARAMETER_1;
    }

    /* Make sure the size isn't past the session view range */
    if (((ULONG_PTR)MiSessionViewStart + MmSessionViewSize -
        (ULONG_PTR)MappedBase) < ViewSize)
    {
        DPRINT1("Size outside of valid range\n");
        return STATUS_INVALID_PARAMETER_2;
    }

    /* Sanity check */
    ASSERT(ViewSize != 0);

    /* Process must be in a session */
    if (PsGetCurrentProcess()->ProcessInSession == FALSE)
    {
        DPRINT1("Process is not in session\n");
        return STATUS_NOT_MAPPED_VIEW;
    }

    /* Compute the correctly aligned base and end addresses */
    StartAddress = (ULONG_PTR)PAGE_ALIGN(MappedBase);
    EndingAddress = ((ULONG_PTR)MappedBase + ViewSize - 1) | (PAGE_SIZE - 1);

    /* Sanity check and grab the session */
    ASSERT(MmIsAddressValid(MmSessionSpace) == TRUE);
    Session = &MmSessionSpace->Session;

    /* Get the hash entry for this allocation */
    Hash = (StartAddress >> 16) % Session->SystemSpaceHashKey;

    /* Lock system space */
    KeAcquireGuardedMutex(Session->SystemSpaceViewLockPointer);

    /* Loop twice so we can try rolling over if needed */
    while (TRUE)
    {
        /* Extract the size and base addresses from the entry */
        Base = Session->SystemSpaceViewTable[Hash].Entry & ~0xFFFF;
        Size = Session->SystemSpaceViewTable[Hash].Entry & 0xFFFF;

        /* Convert the size to bucket chunks */
        Size *= MI_SYSTEM_VIEW_BUCKET_SIZE;

        /* Bail out if this entry fits in here */
        if ((StartAddress >= Base) && (EndingAddress < (Base + Size))) break;

        /* Check if we overflew past the end of the hash table */
        if (++Hash >= Session->SystemSpaceHashSize)
        {
            /* Reset the hash to zero and keep searching from the bottom */
            Hash = 0;
            if (++Count == 2)
            {
                /* But if we overflew twice, then this is not a real mapping */
                KeBugCheckEx(DRIVER_UNMAPPING_INVALID_VIEW,
                             Base,
                             2,
                             0,
                             0);
            }
        }
    }

    /* Make sure the view being mapped is not file-based */
    ControlArea = Session->SystemSpaceViewTable[Hash].ControlArea;
    if (ControlArea->FilePointer != NULL)
    {
        /* It is, so we have to bail out */
        DPRINT1("Only page-filed backed sections can be commited\n");
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return STATUS_ALREADY_COMMITTED;
    }

    /* We don't support LARGE_CONTROL_AREA in ARM3 */
    ASSERT(ControlArea->u.Flags.GlobalOnlyPerSession == 0);
    ASSERT(ControlArea->u.Flags.Rom == 0);
    Segment = ControlArea->Segment;

    /* Find the pages of the segment and make sure they are inside it */
    FirstPage = Session->SystemSpaceViewTable[Hash].StartingPage + ((StartAddress - Base) >> PAGE_SHIFT);
    PageCount = MiAddressToPte(EndingAddress) - MiAddressToPte(StartAddress) + 1;
    if ((FirstPage + PageCount) > Segment->TotalNumberOfPtes)
    {
        DPRINT1("PTE is out of bounds\n");
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return STATUS_INVALID_PARAMETER_2;
    }

    /* Acquire the commit lock, the view gave its chunks prototype PTEs when it was mapped */
    KeAcquireGuardedMutexUnsafe(&MmSectionCommitMutex);
    if (!NT_SUCCESS(MiBuildPagefileProtoPtes(ControlArea, FirstPage, PageCount)))
    {
        KeReleaseGuardedMutexUnsafe(&MmSectionCommitMutex);
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Count all the non-committed PTEs */
    QuotaCharge = (ULONG)PageCount;
    for (Page = FirstPage; Page < (FirstPage + PageCount); Page++)
    {
        if (MiGetPagefileProtoPte(ControlArea, Page)->u.Long) QuotaCharge--;
    }

    /* Was everything committed already? */
    if (!QuotaCharge)
    {
        /* Nothing to do! */
        KeReleaseGuardedMutexUnsafe(&MmSectionCommitMutex);
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return STATUS_SUCCESS;
    }

    /* The pages of this section live in a paging file */
    if (!MiChargeSectionPages(Segment, QuotaCharge))
    {
        KeReleaseGuardedMutexUnsafe(&MmSectionCommitMutex);
        KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
        return STATUS_COMMITMENT_LIMIT;
    }

    /* Pick the template PTE */
    TempPte = Segment->SegmentPteTemplate;
    ASSERT(TempPte.u.Long != 0);

    /* Loop all prototype PTEs to be committed */
    for (Page = FirstPage; Page < (FirstPage + PageCount); Page++)
    {
        /* Make sure the PTE is already invalid */
        PointerPte = MiGetPagefileProtoPte(ControlArea, Page);
        if (PointerPte->u.Long == 0)
        {
            /* And write the invalid PTE */
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        }
    }

    /* Check if we had at least one page charged */
    if (QuotaCharge)
    {
        /* Update the accounting data */
        Segment->NumberOfCommittedPages += QuotaCharge;
        InterlockedExchangeAddSizeT(&MmSharedCommit, QuotaCharge);
    }

    /* Release all */
    KeReleaseGuardedMutexUnsafe(&MmSectionCommitMutex);
    KeReleaseGuardedMutex(Session->SystemSpaceViewLockPointer);
    return STATUS_SUCCESS;
}

VOID
NTAPI
MiDeleteARM3Section(PVOID ObjectBody)
{
    PSECTION SectionObject;
    PCONTROL_AREA ControlArea;
    KIRQL OldIrql;

    SectionObject = (PSECTION)ObjectBody;

    if (SectionObject->u.Flags.Based == 1)
    {
        /* Remove the node from the global section address tree */
        KeAcquireGuardedMutex(&MmSectionBasedMutex);
        MiRemoveNode(&SectionObject->Address, &MmSectionBasedRoot);
        KeReleaseGuardedMutex(&MmSectionBasedMutex);
    }

    /* Lock the PFN database */
    OldIrql = MiAcquirePfnLock();

    ASSERT(SectionObject->Segment);
    ASSERT(SectionObject->Segment->ControlArea);

    ControlArea = SectionObject->Segment->ControlArea;
    ASSERT(ControlArea->u.Flags.BeingDeleted == 0);

    /* Dereference */
    ControlArea->NumberOfSectionReferences--;
    if (SectionObject->u.Flags.UserReference)
        ControlArea->NumberOfUserReferences--;
    if (SectionObject->u.Flags.UserWritable)
        InterlockedDecrement((volatile LONG*)&ControlArea->WritableUserReferences);

    if (ControlArea->FilePointer)
    {
        /* The last section of a file writes its data out right here when it can */
        MiReferenceDataFileMapForIoUnsafe(ControlArea);
        MiReleasePfnLock(OldIrql);
        MiDereferenceDataFileMapForIo(ControlArea);
        return;
    }

    /* Check it. It will delete it if there is no more reference to it */
    MiCheckControlArea(ControlArea, OldIrql);
}

/* SYSTEM CALLS ***************************************************************/

NTSTATUS
NTAPI
NtAreMappedFilesTheSame(IN PVOID File1MappedAsAnImage,
                        IN PVOID File2MappedAsFile)
{
    PVOID AddressSpace;
    PMMVAD Vad1, Vad2;
    PFILE_OBJECT FileObject1, FileObject2;
    NTSTATUS Status;

    /* Lock address space */
    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);

    /* Get the VAD for Address 1 */
    Vad1 = MiLocateAddress(File1MappedAsAnImage);
    if (Vad1 == NULL)
    {
        /* Fail, the address does not exist */
        DPRINT1("No VAD at address 1 %p\n", File1MappedAsAnImage);
        Status = STATUS_INVALID_ADDRESS;
        goto Exit;
    }

    /* Get the VAD for Address 2 */
    Vad2 = MiLocateAddress(File2MappedAsFile);
    if (Vad2 == NULL)
    {
        /* Fail, the address does not exist */
        DPRINT1("No VAD at address 2 %p\n", File2MappedAsFile);
        Status = STATUS_INVALID_ADDRESS;
        goto Exit;
    }

    /* Get the file object pointer for VAD 1 */
    FileObject1 = MiGetFileObjectForVad(Vad1);
    if (FileObject1 == NULL)
    {
        DPRINT1("Failed to get file object for Address 1 %p\n", File1MappedAsAnImage);
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Exit;
    }

    /* Get the file object pointer for VAD 2 */
    FileObject2 = MiGetFileObjectForVad(Vad2);
    if (FileObject2 == NULL)
    {
        DPRINT1("Failed to get file object for Address 2 %p\n", File2MappedAsFile);
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Exit;
    }

    /* Make sure Vad1 is an image mapping */
    if (Vad1->u.VadFlags.VadType != VadImageMap)
    {
        DPRINT1("Address 1 (%p) is not an image mapping\n", File1MappedAsAnImage);
        Status = STATUS_NOT_SAME_DEVICE;
        goto Exit;
    }

    /* SectionObjectPointer is equal if the files are equal */
    if (FileObject1->SectionObjectPointer == FileObject2->SectionObjectPointer)
    {
        Status = STATUS_SUCCESS;
    }
    else
    {
        Status = STATUS_NOT_SAME_DEVICE;
    }

Exit:
    /* Unlock address space */
    MmUnlockAddressSpace(AddressSpace);
    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtCreateSection(OUT PHANDLE SectionHandle,
                IN ACCESS_MASK DesiredAccess,
                IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                IN PLARGE_INTEGER MaximumSize OPTIONAL,
                IN ULONG SectionPageProtection OPTIONAL,
                IN ULONG AllocationAttributes,
                IN HANDLE FileHandle OPTIONAL)
{
    LARGE_INTEGER SafeMaximumSize;
    PVOID SectionObject;
    HANDLE Handle;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    PAGED_CODE();

    /* Check for non-existing flags, the low bits are a preferred node */
    if ((AllocationAttributes & ~(SEC_COMMIT | SEC_RESERVE | SEC_BASED |
                                  SEC_LARGE_PAGES | SEC_IMAGE | SEC_NOCACHE |
                                  SEC_WRITECOMBINE | SEC_64K_PAGES |
                                  SEC_NO_CHANGE | MI_SECTION_NODE_MASK)))
    {
        DPRINT1("Bogus allocation attribute: %lx\n", AllocationAttributes);
        return STATUS_INVALID_PARAMETER_6;
    }

    /* Check for no allocation type */
    if (!(AllocationAttributes & (SEC_COMMIT | SEC_RESERVE | SEC_IMAGE)))
    {
        DPRINT1("Missing allocation type in allocation attributes\n");
        return STATUS_INVALID_PARAMETER_6;
    }

    /* An image with SEC_NOCACHE is one mapped without execute, which only maps read only */
    if ((AllocationAttributes & (SEC_IMAGE | SEC_NOCACHE)) == (SEC_IMAGE | SEC_NOCACHE))
    {
        if (SectionPageProtection != PAGE_READONLY)
            return STATUS_INVALID_PAGE_PROTECTION;
        AllocationAttributes &= ~SEC_NOCACHE;
    }

    /* Check for image allocation with invalid attributes */
    if ((AllocationAttributes & SEC_IMAGE) &&
        (AllocationAttributes & (SEC_COMMIT | SEC_RESERVE | SEC_LARGE_PAGES |
                                 SEC_NOCACHE | SEC_WRITECOMBINE | SEC_NO_CHANGE)))
    {
        DPRINT1("Image allocation with invalid attributes\n");
        return STATUS_INVALID_PARAMETER_6;
    }

    /* Check for allocation type is both commit and reserve */
    if ((AllocationAttributes & SEC_COMMIT) && (AllocationAttributes & SEC_RESERVE))
    {
        DPRINT1("Commit and reserve in the same time\n");
        return STATUS_INVALID_PARAMETER_6;
    }

    /* A section has one page size */
    if ((AllocationAttributes & SEC_LARGE_PAGES) && (AllocationAttributes & SEC_64K_PAGES))
    {
        DPRINT1("Large and 64K pages in the same time\n");
        return STATUS_INVALID_PARAMETER_6;
    }

    /* Now check for valid protection */
    if ((SectionPageProtection & PAGE_NOCACHE) ||
        (SectionPageProtection & PAGE_WRITECOMBINE) ||
        (SectionPageProtection & PAGE_GUARD) ||
        (SectionPageProtection & PAGE_NOACCESS))
    {
        DPRINT1("Sections don't support these protections\n");
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    /* Use a maximum size of zero, if none was specified */
    SafeMaximumSize.QuadPart = 0;

    /* Check for user-mode caller */
    if (PreviousMode != KernelMode)
    {
        /* Enter SEH */
        _SEH2_TRY
        {
            /* Safely check user-mode parameters */
            if (MaximumSize) SafeMaximumSize = ProbeForReadLargeInteger(MaximumSize);
            MaximumSize = &SafeMaximumSize;
            ProbeForWriteHandle(SectionHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else if (!MaximumSize) MaximumSize = &SafeMaximumSize;

    /* Check that MaximumSize is valid if backed by paging file */
    if ((!FileHandle) && (!MaximumSize->QuadPart))
        return STATUS_INVALID_PARAMETER_4;

    /* Create the section */
    Status = MmCreateSection(&SectionObject,
                             DesiredAccess,
                             ObjectAttributes,
                             MaximumSize,
                             SectionPageProtection,
                             AllocationAttributes,
                             FileHandle,
                             NULL);
    if (!NT_SUCCESS(Status))
    {
        /* Drivers mapping firmware and data files get no other trace of a failure */
        if (PreviousMode == KernelMode)
        {
            DPRINT1("Kernel section of 0x%I64x bytes, file %p, attributes 0x%lx failed 0x%lx\n",
                    MaximumSize->QuadPart, FileHandle, AllocationAttributes, Status);
        }
        return Status;
    }

    /* FIXME: Should zero last page for a file mapping */

    /* Now insert the object */
    Status = ObInsertObject(SectionObject,
                            NULL,
                            DesiredAccess,
                            0,
                            NULL,
                            &Handle);
    if (NT_SUCCESS(Status))
    {
        /* Enter SEH */
        _SEH2_TRY
        {
            /* Return the handle safely */
            *SectionHandle = Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Nothing here */
        }
        _SEH2_END;
    }

    /* Return the status */
    return Status;
}

NTSTATUS
NTAPI
NtOpenSection(OUT PHANDLE SectionHandle,
              IN ACCESS_MASK DesiredAccess,
              IN POBJECT_ATTRIBUTES ObjectAttributes)
{
    HANDLE Handle;
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PAGED_CODE();

    /* Check for user-mode caller */
    if (PreviousMode != KernelMode)
    {
        /* Enter SEH */
        _SEH2_TRY
        {
            /* Safely check user-mode parameters */
            ProbeForWriteHandle(SectionHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Try opening the object */
    Status = ObOpenObjectByName(ObjectAttributes,
                                MmSectionObjectType,
                                PreviousMode,
                                NULL,
                                DesiredAccess,
                                NULL,
                                &Handle);

    /* Enter SEH */
    _SEH2_TRY
    {
        /* Return the handle safely */
        *SectionHandle = Handle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Nothing here */
    }
    _SEH2_END;

    /* Return the status */
    return Status;
}

/* Allocation types a caller may map a view with */
#if defined(_M_IX86) || defined(_M_AMD64)
static const ULONG MiValidViewAllocationType = (MEM_TOP_DOWN | MEM_LARGE_PAGES |
        MEM_DOS_LIM | SEC_NO_CHANGE | MEM_RESERVE);
#else
static const ULONG MiValidViewAllocationType = (MEM_TOP_DOWN | MEM_LARGE_PAGES |
        SEC_NO_CHANGE | MEM_RESERVE);
#endif

/**
 * @brief Captures the parameters of a view, references the section and process and maps it.
 *
 * @remarks The inherit disposition and allocation type must already be validated.
 */
static
NTSTATUS
MiMapViewOfSectionFromHandle(
    _In_ HANDLE SectionHandle,
    _In_ HANDLE ProcessHandle,
    _Outptr_result_bytebuffer_(*ViewSize) _Pre_valid_ PVOID *BaseAddress,
    _In_ ULONG_PTR ZeroBits,
    _In_ SIZE_T CommitSize,
    _Inout_opt_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_range_(ViewShare, ViewUnmap) SECTION_INHERIT InheritDisposition,
    _In_ ULONG AllocationType,
    _In_ ULONG Win32Protect)
{
    PVOID SafeBaseAddress;
    LARGE_INTEGER SafeSectionOffset;
    SIZE_T SafeViewSize;
    PSECTION Section;
    PEPROCESS Process;
    NTSTATUS Status;
    ACCESS_MASK DesiredAccess;
    ULONG ProtectionMask;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    /* Convert the protection mask, and validate it */
    ProtectionMask = MiMakeProtectionMask(Win32Protect);
    if (ProtectionMask == MM_INVALID_PROTECTION)
    {
        DPRINT1("Invalid page protection\n");
        return STATUS_INVALID_PAGE_PROTECTION;
    }

    /* Now convert the protection mask into desired section access mask */
    DesiredAccess = MmMakeSectionAccess[ProtectionMask & 0x7];

    /* Assume no section offset */
    SafeSectionOffset.QuadPart = 0;

    /* Enter SEH */
    _SEH2_TRY
    {
        /* Check for unsafe parameters */
        if (PreviousMode != KernelMode)
        {
            /* Probe the parameters */
            ProbeForWritePointer(BaseAddress);
            ProbeForWriteSize_t(ViewSize);
        }

        /* Check if a section offset was given */
        if (SectionOffset)
        {
            /* Check for unsafe parameters and capture section offset */
            if (PreviousMode != KernelMode) ProbeForWriteLargeInteger(SectionOffset);
            SafeSectionOffset = *SectionOffset;
        }

        /* Capture the other parameters */
        SafeBaseAddress = *BaseAddress;
        SafeViewSize = *ViewSize;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Return the exception code */
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Check for kernel-mode address */
    if (SafeBaseAddress > MM_HIGHEST_VAD_ADDRESS)
    {
        DPRINT1("Kernel base not allowed\n");
        return STATUS_INVALID_PARAMETER_3;
    }

    /* Check for range entering kernel-mode */
    if (((ULONG_PTR)MM_HIGHEST_VAD_ADDRESS - (ULONG_PTR)SafeBaseAddress) < SafeViewSize)
    {
        DPRINT1("Overflowing into kernel base not allowed\n");
        return STATUS_INVALID_PARAMETER_3;
    }

    /* Check for invalid zero bits */
    if (ZeroBits)
    {
        if (ZeroBits > MI_MAX_ZERO_BITS)
        {
            DPRINT1("Invalid zero bits\n");
            return STATUS_INVALID_PARAMETER_4;
        }

        if ((((ULONG_PTR)SafeBaseAddress << ZeroBits) >> ZeroBits) != (ULONG_PTR)SafeBaseAddress)
        {
            DPRINT1("Invalid zero bits\n");
            return STATUS_INVALID_PARAMETER_4;
        }

        if (((((ULONG_PTR)SafeBaseAddress + SafeViewSize) << ZeroBits) >> ZeroBits) != ((ULONG_PTR)SafeBaseAddress + SafeViewSize))
        {
            DPRINT1("Invalid zero bits\n");
            return STATUS_INVALID_PARAMETER_4;
        }
    }

    /* Reference the process */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_VM_OPERATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Reference the section */
    Status = ObReferenceObjectByHandle(SectionHandle,
                                       DesiredAccess,
                                       MmSectionObjectType,
                                       PreviousMode,
                                       (PVOID*)&Section,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Process);
        return Status;
    }

    if (Section->u.Flags.PhysicalMemory)
    {
        if (PreviousMode == UserMode &&
            SafeSectionOffset.QuadPart + SafeViewSize > MmHighestPhysicalPage << PAGE_SHIFT)
        {
            DPRINT1("Denying map past highest physical page.\n");
            ObDereferenceObject(Section);
            ObDereferenceObject(Process);
            return STATUS_INVALID_PARAMETER_6;
        }
    }
    else if (!(AllocationType & MEM_DOS_LIM))
    {
        /* Check for non-allocation-granularity-aligned BaseAddress */
        if (SafeBaseAddress != ALIGN_DOWN_POINTER_BY(SafeBaseAddress, MM_VIRTMEM_GRANULARITY))
        {
            DPRINT("BaseAddress is not at 64-kilobyte address boundary.\n");
            ObDereferenceObject(Section);
            ObDereferenceObject(Process);
            return STATUS_MAPPED_ALIGNMENT;
        }

        /* Do the same for the section offset */
        if (SafeSectionOffset.LowPart != ALIGN_DOWN_BY(SafeSectionOffset.LowPart, MM_VIRTMEM_GRANULARITY))
        {
            DPRINT("SectionOffset is not at 64-kilobyte address boundary.\n");
            ObDereferenceObject(Section);
            ObDereferenceObject(Process);
            return STATUS_MAPPED_ALIGNMENT;
        }
    }

    /* Now do the actual mapping */
    Status = MmMapViewOfSection(Section,
                                Process,
                                &SafeBaseAddress,
                                ZeroBits,
                                CommitSize,
                                &SafeSectionOffset,
                                &SafeViewSize,
                                InheritDisposition,
                                AllocationType,
                                Win32Protect);

    if (!NT_SUCCESS(Status) && PreviousMode == KernelMode)
    {
        DPRINT1("Kernel view of 0x%Ix bytes at offset 0x%I64x, protect 0x%lx failed 0x%lx\n",
                SafeViewSize, SafeSectionOffset.QuadPart, Win32Protect, Status);
    }

    /* Return data only on success */
    if (NT_SUCCESS(Status))
    {
        /* Check if this is an image for the current process */
        if ((Section->u.Flags.Image) &&
            (Process == PsGetCurrentProcess()) &&
            (Status != STATUS_IMAGE_NOT_AT_BASE))
        {
            /* Notify the debugger */
            DbgkMapViewOfSection(Section,
                                 SafeBaseAddress,
                                 SafeSectionOffset.LowPart,
                                 SafeViewSize);
        }

        /* Enter SEH */
        _SEH2_TRY
        {
            /* Return parameters to user */
            *BaseAddress = SafeBaseAddress;
            *ViewSize = SafeViewSize;
            if (SectionOffset) *SectionOffset = SafeSectionOffset;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Nothing to do */
        }
        _SEH2_END;
    }

    /* Dereference all objects and return status */
    ObDereferenceObject(Section);
    ObDereferenceObject(Process);
    return Status;
}

NTSTATUS
NTAPI
NtMapViewOfSection(
    _In_ HANDLE SectionHandle,
    _In_ HANDLE ProcessHandle,
    _Outptr_result_bytebuffer_(*ViewSize) _Pre_valid_ PVOID *BaseAddress,
    _In_ ULONG_PTR ZeroBits,
    _In_ SIZE_T CommitSize,
    _Inout_opt_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_range_(ViewShare, ViewUnmap) SECTION_INHERIT InheritDisposition,
    _In_ ULONG AllocationType,
    _In_ ULONG Win32Protect)
{
    /* Check for invalid inherit disposition */
    if ((InheritDisposition < ViewShare) || (InheritDisposition > ViewUnmap))
    {
        DPRINT1("Invalid inherit disposition: %d\n", InheritDisposition);
        return STATUS_INVALID_PARAMETER_8;
    }

    /* The low bits carry a preferred NUMA node plus one, which a single node machine has no use for */
    AllocationType &= ~0x7FUL;

    /* Allow only valid allocation types */
    if (AllocationType & ~MiValidViewAllocationType)
    {
        DPRINT1("Invalid allocation type\n");
        return STATUS_INVALID_PARAMETER_9;
    }

    return MiMapViewOfSectionFromHandle(SectionHandle,
                                        ProcessHandle,
                                        BaseAddress,
                                        ZeroBits,
                                        CommitSize,
                                        SectionOffset,
                                        ViewSize,
                                        InheritDisposition,
                                        AllocationType,
                                        Win32Protect);
}

/**
 * @brief
 * Maps a view of a section into a process, optionally in place of a placeholder.
 *
 * @param[in] SectionHandle
 * The section to map.
 *
 * @param[in] ProcessHandle
 * The process to map the view in.
 *
 * @param[in,out] BaseAddress
 * Address wanted or NULL, receives where the view was mapped.
 *
 * @param[in,out] SectionOffset
 * Offset of the view in the section.
 *
 * @param[in,out] ViewSize
 * Size of the view or zero for the rest of the section, receives the size mapped.
 *
 * @param[in] AllocationType
 * What NtMapViewOfSection takes, or MEM_REPLACE_PLACEHOLDER to map the view over
 * a placeholder of exactly the same address and size.
 *
 * @param[in] PageProtection
 * Protection of the pages of the view.
 *
 * @param[in] ExtendedParameters
 * Address requirements and a NUMA node.
 *
 * @param[in] ExtendedParameterCount
 * Number of extended parameters.
 *
 * @remarks Child processes never inherit the view. Address requirements can only
 * give a highest ending address, which becomes the matching number of zero bits.
 */
NTSTATUS
NTAPI
NtMapViewOfSectionEx(
    _In_ HANDLE SectionHandle,
    _In_ HANDLE ProcessHandle,
    _Inout_ PVOID *BaseAddress,
    _Inout_opt_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_ ULONG AllocationType,
    _In_ ULONG PageProtection,
    _Inout_updates_opt_(ExtendedParameterCount) PMEM_EXTENDED_PARAMETER ExtendedParameters,
    _In_ ULONG ExtendedParameterCount)
{
    MEM_EXTENDED_PARAMETER Parameter;
    MEM_ADDRESS_REQUIREMENTS Requirements;
    ULONG_PTR Highest, ZeroBits = 0;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    if (AllocationType & ~(MiValidViewAllocationType | MEM_REPLACE_PLACEHOLDER))
    {
        DPRINT1("Invalid allocation type 0x%lx\n", AllocationType);
        return STATUS_INVALID_PARAMETER_6;
    }

    /* A placeholder is only ever replaced by a view that is mapped whole */
    if ((AllocationType & MEM_REPLACE_PLACEHOLDER) && (AllocationType & MEM_RESERVE))
    {
        DPRINT1("Cannot replace a placeholder with a reserved view\n");
        return STATUS_INVALID_PARAMETER_6;
    }

    if (ExtendedParameterCount > MemExtendedParameterMax)
        return STATUS_INVALID_PARAMETER_9;

    if (ExtendedParameterCount && !ExtendedParameters)
        return STATUS_INVALID_PARAMETER_8;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(ExtendedParameters, ExtendedParameterCount * sizeof(*ExtendedParameters), sizeof(ULONG64));

        for (i = 0; (i < ExtendedParameterCount) && NT_SUCCESS(Status); i++)
        {
            Parameter = ExtendedParameters[i];
            switch (Parameter.Type)
            {
                case MemExtendedParameterAddressRequirements:
                    if (PreviousMode != KernelMode)
                        ProbeForRead(Parameter.Pointer, sizeof(Requirements), sizeof(PVOID));
                    Requirements = *(PMEM_ADDRESS_REQUIREMENTS)Parameter.Pointer;

                    /* The placeholder already decides where the view goes */
                    if ((AllocationType & MEM_REPLACE_PLACEHOLDER) &&
                        (Requirements.LowestStartingAddress ||
                         Requirements.HighestEndingAddress ||
                         Requirements.Alignment))
                    {
                        Status = STATUS_INVALID_PARAMETER;
                        break;
                    }

                    if (Requirements.LowestStartingAddress ||
                        (Requirements.Alignment > MM_VIRTMEM_GRANULARITY))
                    {
                        Status = STATUS_NOT_SUPPORTED;
                        break;
                    }

                    /* Take as many zero bits as keep the view below the highest address */
                    Highest = (ULONG_PTR)Requirements.HighestEndingAddress;
                    ZeroBits = 0;
                    if (Highest)
                    {
                        while ((MAXULONG_PTR >> ZeroBits) > Highest)
                            ZeroBits++;
                    }
                    break;

                /* There is only one node, every view already comes from it */
                case MemExtendedParameterNumaNode:
                    break;

                case MemExtendedParameterPartitionHandle:
                case MemExtendedParameterUserPhysicalHandle:
                case MemExtendedParameterAttributeFlags:
                case MemExtendedParameterImageMachine:
                    Status = STATUS_NOT_SUPPORTED;
                    break;

                default:
                    Status = STATUS_INVALID_PARAMETER;
                    break;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Unusable extended parameter: 0x%lx\n", Status);
        return Status;
    }

    return MiMapViewOfSectionFromHandle(SectionHandle,
                                        ProcessHandle,
                                        BaseAddress,
                                        ZeroBits,
                                        0,
                                        SectionOffset,
                                        ViewSize,
                                        ViewUnmap,
                                        AllocationType,
                                        PageProtection);
}

NTSTATUS
NTAPI
NtUnmapViewOfSection(IN HANDLE ProcessHandle,
                     IN PVOID BaseAddress)
{
    return NtUnmapViewOfSectionEx(ProcessHandle, BaseAddress, 0);
}

#ifndef MEM_UNMAP_WITH_TRANSIENT_BOOST
#define MEM_UNMAP_WITH_TRANSIENT_BOOST 0x00000001
#endif

/**
 * @brief
 * Unmaps a view of a section from a process.
 *
 * @param[in] ProcessHandle
 * The process the view is mapped in.
 *
 * @param[in] BaseAddress
 * The base address of the view.
 *
 * @param[in] Flags
 * MEM_UNMAP_WITH_TRANSIENT_BOOST, a scheduling hint that is accepted and not acted on.
 * MEM_PRESERVE_PLACEHOLDER, which turns a view that replaced a placeholder back into one.
 *
 * @return
 * STATUS_SUCCESS, STATUS_INVALID_PARAMETER_3 for unknown flags,
 * STATUS_NOT_MAPPED_VIEW, STATUS_CONFLICTING_ADDRESSES for a view that never
 * was a placeholder, or the status of referencing the process.
 */
NTSTATUS
NTAPI
NtUnmapViewOfSectionEx(
    _In_ HANDLE ProcessHandle,
    _In_opt_ PVOID BaseAddress,
    _In_ ULONG Flags)
{
    PEPROCESS Process;
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    if (Flags & ~(MEM_UNMAP_WITH_TRANSIENT_BOOST | MEM_PRESERVE_PLACEHOLDER))
        return STATUS_INVALID_PARAMETER_3;

    /* Don't allowing mapping kernel views */
    if ((PreviousMode == UserMode) && (BaseAddress > MM_HIGHEST_USER_ADDRESS))
    {
        DPRINT1("Trying to unmap a kernel view\n");
        return STATUS_NOT_MAPPED_VIEW;
    }

    /* Reference the process */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_VM_OPERATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Unmap the view */
    Status = MiUnmapViewOfSection(Process,
                                  BaseAddress,
                                  0,
                                  (Flags & MEM_PRESERVE_PLACEHOLDER) != 0);

    /* Dereference the process and return status */
    ObDereferenceObject(Process);
    return Status;
}

NTSTATUS
NTAPI
NtExtendSection(IN HANDLE SectionHandle,
                IN OUT PLARGE_INTEGER NewMaximumSize)
{
    LARGE_INTEGER SafeNewMaximumSize;
    PSECTION Section;
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    /* Check for user-mode parameters */
    if (PreviousMode != KernelMode)
    {
        /* Enter SEH */
        _SEH2_TRY
        {
            /* Probe and capture the maximum size, it's both read and write */
            ProbeForWriteLargeInteger(NewMaximumSize);
            SafeNewMaximumSize = *NewMaximumSize;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        /* Just read the size directly */
        SafeNewMaximumSize = *NewMaximumSize;
    }

    /* Reference the section */
    Status = ObReferenceObjectByHandle(SectionHandle,
                                       SECTION_EXTEND_SIZE,
                                       MmSectionObjectType,
                                       PreviousMode,
                                       (PVOID*)&Section,
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    Status = MmExtendSection(Section, &SafeNewMaximumSize);

    /* Dereference the section */
    ObDereferenceObject(Section);

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            /* Write back the new size */
            *NewMaximumSize = SafeNewMaximumSize;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

/**
 * @brief Queries the information of a section object.
 *
 * @param[in] SectionHandle
 * Handle to the section, opened with SECTION_QUERY access.
 *
 * @param[in] SectionInformationClass
 * SectionBasicInformation, or SectionImageInformation for an image section.
 *
 * @param[out] SectionInformation
 * Receives the information.
 *
 * @param[in] SectionInformationLength
 * Size of the buffer.
 *
 * @param[out] ResultLength
 * Receives the number of bytes written.
 */
NTSTATUS
NTAPI
NtQuerySection(
    _In_ HANDLE SectionHandle,
    _In_ SECTION_INFORMATION_CLASS SectionInformationClass,
    _Out_ PVOID SectionInformation,
    _In_ SIZE_T SectionInformationLength,
    _Out_opt_ PSIZE_T ResultLength)
{
    PSECTION Section;
    KPROCESSOR_MODE PreviousMode;
    NTSTATUS Status;
    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(SectionInformation,
                          SectionInformationLength,
                          __alignof(ULONG));
            if (ResultLength != NULL)
            {
                ProbeForWrite(ResultLength,
                              sizeof(*ResultLength),
                              __alignof(SIZE_T));
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    if (SectionInformationClass == SectionBasicInformation)
    {
        if (SectionInformationLength < sizeof(SECTION_BASIC_INFORMATION))
            return STATUS_INFO_LENGTH_MISMATCH;
    }
    else if (SectionInformationClass == SectionImageInformation)
    {
        if (SectionInformationLength < sizeof(SECTION_IMAGE_INFORMATION))
            return STATUS_INFO_LENGTH_MISMATCH;
    }
    else
    {
        return STATUS_INVALID_INFO_CLASS;
    }

    Status = ObReferenceObjectByHandle(SectionHandle,
                                       SECTION_QUERY,
                                       MmSectionObjectType,
                                       PreviousMode,
                                       (PVOID*)&Section,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to reference section: 0x%lx\n", Status);
        return Status;
    }

    if (SectionInformationClass == SectionBasicInformation)
    {
        SECTION_BASIC_INFORMATION Sbi = { 0 };

        Sbi.Size = Section->SizeOfSection;
        if (!Section->u.Flags.Image)
            Sbi.BaseAddress = Section->Segment->BasedAddress;

        if (Section->u.Flags.File)
            Sbi.Attributes |= SEC_FILE;
        if (Section->u.Flags.Image)
            Sbi.Attributes |= SEC_IMAGE;
        if (Section->u.Flags.Commit)
            Sbi.Attributes |= SEC_COMMIT;
        if (Section->u.Flags.Reserve)
            Sbi.Attributes |= SEC_RESERVE;
        if (Section->u.Flags.Based)
            Sbi.Attributes |= SEC_BASED;

        _SEH2_TRY
        {
            *((SECTION_BASIC_INFORMATION*)SectionInformation) = Sbi;
            if (ResultLength != NULL)
                *ResultLength = sizeof(Sbi);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else if (!Section->u.Flags.Image)
    {
        Status = STATUS_SECTION_NOT_IMAGE;
    }
    else
    {
        _SEH2_TRY
        {
            *((PSECTION_IMAGE_INFORMATION)SectionInformation) = *Section->Segment->u2.ImageInformation;
            if (ResultLength != NULL)
                *ResultLength = sizeof(SECTION_IMAGE_INFORMATION);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    ObDereferenceObject(Section);
    return Status;
}

/* EOF */
