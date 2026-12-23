/*
 * PROJECT:     ReactOS Display Driver Model
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Legacy shared allocation translation
 */

#undef DXGKDDI_INTERFACE_VERSION
#define DXGKDDI_INTERFACE_VERSION DXGKDDI_INTERFACE_VERSION_WIN7
#include <gdi32_vista.h>

/* The kernel consumes extended allocation records even for a legacy open. */
NTSTATUS
WINAPI
D3DKMTOpenResource(
    _Inout_ D3DKMT_OPENRESOURCE *Open)
{
    D3DKMT_OPENRESOURCE Request;
    D3DDDI_OPENALLOCATIONINFO2 Single = {0};
    D3DDDI_OPENALLOCATIONINFO2 *Entries = &Single;
    D3DDDI_OPENALLOCATIONINFO *Legacy;
    NTSTATUS Status;
    UINT Index, Count;

    if (!Open)
        return STATUS_INVALID_PARAMETER;

    Request = *Open;
    Count = Request.NumAllocations;
    Legacy = Request.pOpenAllocationInfo;
    if (Count && !Legacy)
        return STATUS_INVALID_PARAMETER;

    if (Count > 1)
    {
        if ((SIZE_T)Count > MAXULONG_PTR / sizeof(*Entries))
            return STATUS_NO_MEMORY;

        Entries = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(*Entries));
        if (!Entries)
            return STATUS_NO_MEMORY;
    }

    for (Index = 0; Index < Count; Index++)
    {
        Entries[Index].hAllocation = Legacy[Index].hAllocation;
        Entries[Index].pPrivateDriverData = Legacy[Index].pPrivateDriverData;
        Entries[Index].PrivateDriverDataSize = Legacy[Index].PrivateDriverDataSize;
    }

    Request.pOpenAllocationInfo2 = Entries;
    Status = NtGdiDdDDIOpenResource(&Request);
    Open->TotalPrivateDriverDataBufferSize = Request.TotalPrivateDriverDataBufferSize;
    if (NT_SUCCESS(Status))
    {
        Open->hResource = Request.hResource;
        for (Index = 0; Index < Count; Index++)
        {
            Legacy[Index].hAllocation = Entries[Index].hAllocation;
            Legacy[Index].pPrivateDriverData = Entries[Index].pPrivateDriverData;
            Legacy[Index].PrivateDriverDataSize = Entries[Index].PrivateDriverDataSize;
        }
    }

    if (Entries != &Single)
        HeapFree(GetProcessHeap(), 0, Entries);

    return Status;
}
