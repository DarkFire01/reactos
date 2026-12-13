/*
 * PROJECT:     ReactOS Prefetch client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Offering pages to the memory manager and taking them back
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pfclient.h"

/* Page priority used for offer priorities outside 1 to 4 */
#define PFS_DEFAULT_PAGE_PRIORITY   5

/* FUNCTIONS *****************************************************************/

static
VOID
PfspCheckPageRange(
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    if (((ULONG_PTR)Address & (PAGE_SIZE - 1)) || (Size & (PAGE_SIZE - 1)))
        PfspRaiseCorruption();
}

VOID
PfspOfferPages(
    _In_ PVOID Address,
    _In_ SIZE_T Size,
    _In_ ULONG Priority)
{
    MEMORY_RANGE_ENTRY Range;
    ULONG ThreadPriority = 0;
    ULONG PagePriority;
    DWORD OldProtect = 0;
    NTSTATUS Status;

    PfspCheckPageRange(Address, Size);

    if (VirtualAlloc(Address, Size, MEM_RESET, PAGE_READWRITE) != Address)
        PfspRaiseCorruption();

    Status = NtQueryInformationThread(NtCurrentThread(),
                                      ThreadPagePriority,
                                      &ThreadPriority,
                                      sizeof(ThreadPriority),
                                      NULL);
    if (NT_SUCCESS(Status))
    {
        /* Lower offer priorities map to higher page priorities */
        if (Priority >= 1 && Priority <= 4)
            PagePriority = PFS_DEFAULT_PAGE_PRIORITY - Priority;
        else
            PagePriority = PFS_DEFAULT_PAGE_PRIORITY;

        /* Only ever demote the pages below what the thread would give them */
        if (PagePriority < ThreadPriority)
        {
            Range.VirtualAddress = Address;
            Range.NumberOfBytes = Size;
            NtSetInformationVirtualMemory(NtCurrentProcess(),
                                          VmPagePriorityInformation,
                                          1,
                                          &Range,
                                          &PagePriority,
                                          sizeof(PagePriority));
        }
    }

    /* Any touch of an offered block before the reclaim is a bug in the caller */
    if (!VirtualProtect(Address, Size, PAGE_NOACCESS, &OldProtect))
        PfspRaiseCorruption();
    if (OldProtect != PAGE_READWRITE)
        PfspRaiseCorruption();
}

BOOL
PfspReclaimPages(
    _In_ PVOID Address,
    _In_ SIZE_T Size)
{
    DWORD OldProtect = 0;

    PfspCheckPageRange(Address, Size);

    if (!VirtualProtect(Address, Size, PAGE_READWRITE, &OldProtect))
        PfspRaiseCorruption();
    if (OldProtect != PAGE_NOACCESS)
        PfspRaiseCorruption();

    return VirtualAlloc(Address, Size, MEM_RESET_UNDO, PAGE_READWRITE) != NULL;
}
