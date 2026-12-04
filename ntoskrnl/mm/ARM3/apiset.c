/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     API set schema shared with every process
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

#define TAG_APISET 'sipA'

/* Larger files are not taken for a schema image */
#define MI_APISET_FILE_LIMIT (16 * 1024 * 1024)

/* GLOBALS ********************************************************************/

/* Pagefile backed copy of the .apiset section, mapped into each new process */
static PVOID MiApiSetSchemaSection;

/* FUNCTIONS ******************************************************************/

/**
 * @brief Reads a whole file into paged pool.
 */
static
NTSTATUS
MiReadApiSetSchemaFile(
    _In_ PCUNICODE_STRING Path,
    _Outptr_result_bytebuffer_(*Size) PUCHAR *Data,
    _Out_ PULONG Size)
{
    OBJECT_ATTRIBUTES Attributes;
    FILE_STANDARD_INFORMATION Info;
    IO_STATUS_BLOCK Iosb;
    HANDLE File;
    PUCHAR Buffer;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes,
                               (PUNICODE_STRING)Path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    Status = ZwOpenFile(&File,
                        FILE_READ_DATA | SYNCHRONIZE,
                        &Attributes,
                        &Iosb,
                        FILE_SHARE_READ,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwQueryInformationFile(File, &Iosb, &Info, sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Info.EndOfFile.QuadPart == 0 || Info.EndOfFile.QuadPart > MI_APISET_FILE_LIMIT)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }

    Buffer = ExAllocatePoolWithTag(PagedPool, Info.EndOfFile.LowPart, TAG_APISET);
    if (!Buffer)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Status = ZwReadFile(File, NULL, NULL, NULL, &Iosb, Buffer, Info.EndOfFile.LowPart, NULL, NULL);
    if (!NT_SUCCESS(Status) || Iosb.Information != Info.EndOfFile.LowPart)
    {
        ExFreePoolWithTag(Buffer, TAG_APISET);
        if (NT_SUCCESS(Status))
            Status = STATUS_END_OF_FILE;
        goto Exit;
    }

    *Data = Buffer;
    *Size = Info.EndOfFile.LowPart;

Exit:
    ZwClose(File);
    return Status;
}

/**
 * @brief Finds the .apiset section in the file layout of an image.
 */
static
PIMAGE_SECTION_HEADER
MiFindApiSetSection(
    _In_reads_bytes_(Size) PUCHAR Data,
    _In_ ULONG Size)
{
    static const UCHAR SectionName[IMAGE_SIZEOF_SHORT_NAME] = ".apiset";
    PIMAGE_SECTION_HEADER Section;
    PIMAGE_NT_HEADERS NtHeaders;
    ULONG Index;

    if (!NT_SUCCESS(RtlImageNtHeaderEx(0, Data, Size, &NtHeaders)))
        return NULL;

    Section = IMAGE_FIRST_SECTION(NtHeaders);
    if ((PUCHAR)(Section + NtHeaders->FileHeader.NumberOfSections) > Data + Size)
        return NULL;

    for (Index = 0; Index < NtHeaders->FileHeader.NumberOfSections; Index++, Section++)
    {
        if (RtlCompareMemory(Section->Name, SectionName, sizeof(SectionName)) == sizeof(SectionName))
            return Section;
    }

    return NULL;
}

/**
 * @brief Loads the API set schema from apisetschema.dll.
 *
 * @remarks Runs once in phase 1, after \SystemRoot exists and before the first
 * user process is created.
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
MmInitializeApiSetSchema(VOID)
{
    UNICODE_STRING Path = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\apisetschema.dll");
    PIMAGE_SECTION_HEADER Header;
    LARGE_INTEGER SectionSize;
    PVOID Section, View;
    SIZE_T ViewSize;
    PUCHAR Data;
    ULONG Size, Copy;
    NTSTATUS Status;

    Status = MiReadApiSetSchemaFile(&Path, &Data, &Size);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("No API set schema, %wZ could not be read (0x%lx)\n", &Path, Status);
        return Status;
    }

    Header = MiFindApiSetSection(Data, Size);
    if (!Header || Header->Misc.VirtualSize == 0)
    {
        DPRINT1("%wZ has no .apiset section\n", &Path);
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }

    /* The section takes its virtual size, file data past the raw size reads as zero */
    Copy = min(Header->SizeOfRawData, Header->Misc.VirtualSize);
    if (Header->PointerToRawData > Size || Copy > Size - Header->PointerToRawData)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }

    SectionSize.QuadPart = Header->Misc.VirtualSize;
    Status = MmCreateSection(&Section,
                             SECTION_ALL_ACCESS,
                             NULL,
                             &SectionSize,
                             PAGE_READWRITE,
                             SEC_COMMIT,
                             NULL,
                             NULL);
    if (!NT_SUCCESS(Status))
        goto Exit;

    View = NULL;
    ViewSize = 0;
    Status = MmMapViewInSystemSpace(Section, &View, &ViewSize);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Section);
        goto Exit;
    }

    RtlCopyMemory(View, Data + Header->PointerToRawData, Copy);
    MmUnmapViewInSystemSpace(View);

    MiApiSetSchemaSection = Section;

Exit:
    ExFreePoolWithTag(Data, TAG_APISET);
    return Status;
}

/**
 * @brief Maps the API set schema into a process and points its PEB at it.
 *
 * @remarks The caller is attached to the process. Without a schema the PEB keeps
 * a NULL ApiSetMap.
 */
NTSTATUS
NTAPI
MiMapApiSetSchema(
    _In_ PEPROCESS Process,
    _Inout_ PPEB Peb)
{
    LARGE_INTEGER Offset;
    SIZE_T ViewSize;
    PVOID View;
    NTSTATUS Status;

    if (!MiApiSetSchemaSection)
        return STATUS_SUCCESS;

    View = NULL;
    ViewSize = 0;
    Offset.QuadPart = 0;
    Status = MmMapViewOfSection(MiApiSetSchemaSection,
                                Process,
                                &View,
                                0,
                                0,
                                &Offset,
                                &ViewSize,
                                ViewShare,
                                MEM_TOP_DOWN,
                                PAGE_READONLY);
    if (!NT_SUCCESS(Status))
        return Status;

    _SEH2_TRY
    {
        Peb->ApiSetMap = View;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}
