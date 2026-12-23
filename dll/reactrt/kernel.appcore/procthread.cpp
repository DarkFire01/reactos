/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Serialized process and thread attribute lists
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

/*
 * A blob is a header, the entries and then the data of the entries that point to it:
 *   ULONG Count, ULONG DataSize, Count entries of { ULONG Attribute, ULONG Size, ULONG64 Value }.
 * Values of up to eight bytes sit in the entry; larger ones, and the Win32k filter, sit behind the
 * entries and Value holds their offset from the start of the blob. Even an empty blob has one entry.
 */
typedef struct _AC_ATTRIBUTE_ENTRY
{
    ULONG Attribute;
    ULONG Size;
    ULONG64 Value;
} AC_ATTRIBUTE_ENTRY, *PAC_ATTRIBUTE_ENTRY;

typedef struct _AC_ATTRIBUTE_BLOB
{
    ULONG Count;
    ULONG DataSize;
    AC_ATTRIBUTE_ENTRY Entries[1];
} AC_ATTRIBUTE_BLOB, *PAC_ATTRIBUTE_BLOB;

/* The attributes a blob can carry */
#define AC_ATTRIBUTE_MITIGATION         0x00020007
#define AC_ATTRIBUTE_CHILD_PROCESS      0x0002000E
#define AC_ATTRIBUTE_ALL_PACKAGES       0x0002000F
#define AC_ATTRIBUTE_WIN32K_FILTER      0x00020010

namespace
{
    BOOLEAN
    IsStoredBehind(
        _In_ const AC_ATTRIBUTE_ENTRY *Entry)
    {
        return Entry->Size > sizeof(Entry->Value) || Entry->Attribute == AC_ATTRIBUTE_WIN32K_FILTER;
    }

    /* Checks every entry once for kind, size and repeats, and sums up the blob they make */
    HRESULT
    MeasureBlob(
        _In_ ULONG Count,
        _In_reads_(Count) const AC_ATTRIBUTE_ENTRY *Entries,
        _Out_ PULONG BlobSize)
    {
        ULONG Size = sizeof(AC_ATTRIBUTE_BLOB);
        ULONG Seen = 0;

        *BlobSize = 0;
        for (ULONG Index = 0; Index < Count; Index++)
        {
            const AC_ATTRIBUTE_ENTRY *Entry = &Entries[Index];
            ULONG Expected;
            ULONG Bit;

            switch (Entry->Attribute)
            {
                case AC_ATTRIBUTE_MITIGATION:
                    Bit = 0x8;
                    Expected = 2 * sizeof(ULONG64);
                    break;
                case AC_ATTRIBUTE_CHILD_PROCESS:
                    Bit = 0x1;
                    Expected = sizeof(ULONG);
                    break;
                case AC_ATTRIBUTE_ALL_PACKAGES:
                    Bit = 0x2;
                    Expected = sizeof(ULONG);
                    break;
                case AC_ATTRIBUTE_WIN32K_FILTER:
                    Bit = 0x4;
                    Expected = 2 * sizeof(ULONG);
                    break;
                default:
                    return E_NOTIMPL;
            }

            if ((Seen & Bit) || Entry->Size != Expected)
                return E_INVALIDARG;
            Seen |= Bit;

            if (Index)
                Size += sizeof(AC_ATTRIBUTE_ENTRY);
            if (IsStoredBehind(Entry))
                Size += Entry->Size;
        }

        *BlobSize = Size;
        return S_OK;
    }

    HRESULT
    LastErrorResult(VOID)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
}

extern "C"
HRESULT
WINAPI
GenerateProcThreadAttributeBlob(
    _In_ ULONG attributeCount,
    _In_reads_(attributeCount) const AC_ATTRIBUTE_ENTRY *attributes,
    _Outptr_result_bytebuffer_(*blobSize) PVOID *blob,
    _Out_ PULONG blobSize)
{
    PAC_ATTRIBUTE_BLOB Blob;
    PBYTE Data;
    ULONG Size;
    HRESULT Status;

    *blob = nullptr;
    *blobSize = 0;
    Status = MeasureBlob(attributeCount, attributes, &Size);
    if (FAILED(Status))
        return Status;

    Blob = (PAC_ATTRIBUTE_BLOB)LocalAlloc(LMEM_FIXED, Size);
    if (!Blob)
        return LastErrorResult();
    RtlZeroMemory(Blob, Size);
    *blob = Blob;
    *blobSize = Size;
    if (!attributeCount)
        return S_OK;

    Blob->Count = attributeCount;
    RtlCopyMemory(Blob->Entries, attributes, attributeCount * sizeof(*attributes));

    /* Pointed to data moves behind the entries and the pointer becomes an offset */
    Data = (PBYTE)&Blob->Entries[attributeCount];
    for (ULONG Index = 0; Index < attributeCount; Index++)
    {
        PAC_ATTRIBUTE_ENTRY Entry = &Blob->Entries[Index];

        if (!IsStoredBehind(Entry))
            continue;
        RtlCopyMemory(Data, (const VOID *)(ULONG_PTR)attributes[Index].Value, Entry->Size);
        Entry->Value = (ULONG)(Data - (PBYTE)Blob);
        Blob->DataSize += Entry->Size;
        Data += Entry->Size;
    }
    return S_OK;
}

extern "C"
HRESULT
WINAPI
BuildProcThreadAttributeListFromBlob(
    _In_ ULONG blobSize,
    _In_reads_bytes_(blobSize) const VOID *blob,
    _In_ ULONG extraAttributeCount,
    _Outptr_ LPPROC_THREAD_ATTRIBUTE_LIST *attributeList)
{
    const AC_ATTRIBUTE_BLOB *Blob = (const AC_ATTRIBUTE_BLOB *)blob;
    const BYTE *Start = (const BYTE *)blob;
    const BYTE *End = Start + blobSize;
    LPPROC_THREAD_ATTRIBUTE_LIST List;
    ULONG64 Entries;
    SIZE_T ListSize = 0;
    PBYTE Data;
    ULONG Measured;
    HRESULT Status;

    *attributeList = nullptr;
    if (blobSize < sizeof(AC_ATTRIBUTE_BLOB))
        return E_INVALIDARG;

    /* Room taken by every entry past the first */
    Entries = Blob->Count ? (ULONG64)(Blob->Count - 1) * sizeof(AC_ATTRIBUTE_ENTRY) : 0;
    if (blobSize < Entries + sizeof(AC_ATTRIBUTE_BLOB))
        return E_INVALIDARG;

    Status = MeasureBlob(Blob->Count, Blob->Entries, &Measured);
    if (FAILED(Status))
        return Status;
    if (Measured != blobSize || Blob->DataSize > Measured || Measured - Blob->DataSize != Entries + sizeof(AC_ATTRIBUTE_BLOB))
        return E_INVALIDARG;

    /* The list, then a copy of the data its pointers refer to */
    InitializeProcThreadAttributeList(nullptr, Blob->Count + extraAttributeCount, 0, &ListSize);
    List = (LPPROC_THREAD_ATTRIBUTE_LIST)LocalAlloc(LMEM_FIXED, ListSize + Blob->DataSize);
    if (!List)
        return LastErrorResult();
    InitializeProcThreadAttributeList(List, Blob->Count + extraAttributeCount, 0, &ListSize);

    Data = (PBYTE)List + ListSize;
    for (ULONG Index = 0; Index < Blob->Count; Index++)
    {
        const AC_ATTRIBUTE_ENTRY *Entry = &Blob->Entries[Index];
        PVOID Value;

        if (IsStoredBehind(Entry))
        {
            const BYTE *Source = Start + (ULONG)Entry->Value;
            const BYTE *SourceEnd = Source + Entry->Size;

            if (Source < Start || Source >= End || SourceEnd <= Start || SourceEnd > End)
            {
                LocalFree(List);
                return E_INVALIDARG;
            }
            RtlCopyMemory(Data, Source, Entry->Size);
            Value = Data;
            Data += Entry->Size;
        }
        else
        {
            Value = (PVOID)&Entry->Value;
        }

        if (!UpdateProcThreadAttribute(List, 0, Entry->Attribute, Value, Entry->Size, nullptr, nullptr))
        {
            Status = LastErrorResult();
            LocalFree(List);
            return Status;
        }
    }

    *attributeList = List;
    return S_OK;
}
