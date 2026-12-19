/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtCreateUserProcess and process parameter capture
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* DEFINITIONS ***************************************************************/

#define TAG_PS_PARAMS               'bPsP'
#define TAG_PS_CREATE               'cPsP'

/* Process creation flags NtCreateUserProcess refuses */
#define PSP_CREATE_PROCESS_BAD_FLAGS    0xFF317838

/* Parameter flags a caller may not pass in, NORMALIZED is checked separately */
#define PSP_PARAMS_BAD_FLAGS            0xF4010E10
#define PSP_PARAMS_EXCLUSIVE_FLAGS      0x01000060
#define PSP_PARAMS_STRIPPED_FLAGS       0x00004000

/* The current directory buffer always gets 260 characters */
#define PSP_PATH_CHARACTERS             260
#define PSP_CURDIR_MAXIMUM_LENGTH       (PSP_PATH_CHARACTERS * sizeof(WCHAR))

/* Smallest region reserved for the parameters in the new process */
#define PSP_PARAMS_MINIMUM_REGION       0x20000

/* Initial thread stack */
#define PSP_MINIMUM_STACK_RESERVE       0x40000
#define PSP_STACK_RANDOM_SLOTS          0x80

/* Fields that follow EnvironmentSize in the Windows 11 parameter block */
typedef struct _PSP_PARAMETERS_TAIL
{
    SIZE_T EnvironmentVersion;
    PVOID PackageDependencyData;
    ULONG ProcessGroupId;
    ULONG LoaderThreads;
    UNICODE_STRING RedirectionDllName;
    UNICODE_STRING HeapPartitionName;
    PULONGLONG DefaultThreadpoolCpuSetMasks;
    ULONG DefaultThreadpoolCpuSetMaskCount;
    ULONG DefaultThreadpoolThreadMaximum;
    ULONG HeapMemoryTypeMask;
} PSP_PARAMETERS_TAIL, *PPSP_PARAMETERS_TAIL;

#define PSP_PARAMS_TAIL_OFFSET \
    (FIELD_OFFSET(RTL_USER_PROCESS_PARAMETERS, EnvironmentSize) + sizeof(SIZE_T))

#ifdef _WIN64
#define PSP_PARAMS_HEADER_SIZE      0x450
#else
#define PSP_PARAMS_HEADER_SIZE      0x2C8
#endif

#define PspParametersTail(Params) \
    ((PPSP_PARAMETERS_TAIL)((PUCHAR)(Params) + PSP_PARAMS_TAIL_OFFSET))

C_ASSERT(PSP_PARAMS_TAIL_OFFSET + sizeof(PSP_PARAMETERS_TAIL) <= PSP_PARAMS_HEADER_SIZE);
#ifdef _WIN64
C_ASSERT(PSP_PARAMS_TAIL_OFFSET + FIELD_OFFSET(PSP_PARAMETERS_TAIL, RedirectionDllName) == 0x410);
C_ASSERT(PSP_PARAMS_TAIL_OFFSET + FIELD_OFFSET(PSP_PARAMETERS_TAIL, HeapMemoryTypeMask) == 0x440);
#endif

/* Everything NtCreateUserProcess learned from the attribute list */
typedef struct _PSP_CREATE_CONTEXT
{
    ULONG64 Present;
    HANDLE ParentProcess;
    HANDLE DebugObject;
    HANDLE Token;
    PCLIENT_ID ClientId;
    PVOID *TebAddress;
    PSECTION_IMAGE_INFORMATION ImageInfo;
    UNICODE_STRING ImageName;
    UCHAR PriorityClass;
    ULONG ErrorMode;
    ULONG ChildPolicy;
    ULONG StdHandleState;
    ULONG StdHandleSubsystem;
    PHANDLE JobHandles;
    ULONG JobCount;
    PHANDLE InheritHandles;
    ULONG InheritCount;
} PSP_CREATE_CONTEXT, *PPSP_CREATE_CONTEXT;

#define PspAttributeBit(Attribute)  (1ULL << ((Attribute) & 63))

#if defined(_M_AMD64)
#define PSP_NATIVE_MACHINE          IMAGE_FILE_MACHINE_AMD64
#elif defined(_M_IX86)
#define PSP_NATIVE_MACHINE          IMAGE_FILE_MACHINE_I386
#elif defined(_M_ARM64)
#define PSP_NATIVE_MACHINE          IMAGE_FILE_MACHINE_ARM64
#else
#define PSP_NATIVE_MACHINE          IMAGE_FILE_MACHINE_ARMNT
#endif

/* PRIVATE FUNCTIONS *********************************************************/

/**
 * @brief Captures one string descriptor of a parameter block.
 *
 * The buffer stays where it is; only its descriptor is validated and its
 * maximum length set to what the captured block will reserve.
 */
static
NTSTATUS
PspCaptureParameterString(
    _In_ PCUNICODE_STRING Source,
    _In_ BOOLEAN Probe,
    _Out_ PUNICODE_STRING Captured)
{
    *Captured = *Source;

    if (Captured->Length & 1)
        return STATUS_INVALID_PARAMETER;

    if (Captured->Buffer == NULL)
    {
        if (Captured->Length != 0)
            return STATUS_INVALID_PARAMETER;

        Captured->MaximumLength = 0;
        return STATUS_SUCCESS;
    }

    /* Room for a terminator must fit in a counted string */
    if (Captured->Length > MAXUSHORT - 3)
        return STATUS_INVALID_PARAMETER;

    Captured->MaximumLength = Captured->Length + sizeof(UNICODE_NULL);
    if (Probe)
        ProbeForRead(Captured->Buffer, Captured->Length, sizeof(UCHAR));

    return STATUS_SUCCESS;
}

/**
 * @brief Appends a captured string to a parameter block being built.
 */
static
VOID
PspPlaceParameterString(
    _In_ PCUNICODE_STRING Source,
    _Out_ PUNICODE_STRING Target,
    _Inout_ PUCHAR *Cursor)
{
    *Target = *Source;
    if (Source->Buffer == NULL)
        return;

    Target->Buffer = (PWSTR)*Cursor;
    RtlCopyMemory(*Cursor, Source->Buffer, Source->Length);
    RtlZeroMemory(*Cursor + Source->Length, Source->MaximumLength - Source->Length);
    *Cursor += Source->MaximumLength;
}

/**
 * @brief Checks an environment block and trims anything after its terminator.
 */
static
NTSTATUS
PspCheckEnvironment(
    _In_reads_bytes_(*Size) PCWSTR Environment,
    _Inout_ PSIZE_T Size)
{
    SIZE_T Count = *Size / sizeof(WCHAR);
    SIZE_T Index;
    ULONG Equals;
    BOOLEAN LeadingEquals;

    /* A block may start with one empty string */
    Index = (Count != 0 && Environment[0] == UNICODE_NULL) ? 1 : 0;

    while (Index < Count)
    {
        if (Environment[Index] == UNICODE_NULL)
        {
            *Size = (Index + 1) * sizeof(WCHAR);
            return STATUS_SUCCESS;
        }

        /* Every entry needs a separator; drive entries such as =C:=C:\ need two */
        LeadingEquals = (Environment[Index] == L'=');
        Equals = 0;
        while (Index < Count && Environment[Index] != UNICODE_NULL)
        {
            if (Environment[Index] == L'=')
                Equals++;
            Index++;
        }

        if (Equals == 0 || (LeadingEquals && Equals < 2))
            return STATUS_INVALID_PARAMETER;

        Index++;
    }

    return STATUS_INVALID_PARAMETER;
}

/**
 * @brief Builds the system directory path used as current directory for
 *        parameters captured on behalf of the kernel.
 */
static
VOID
PspGetSystemCurrentDirectory(
    _Out_writes_(BufferCount) PWCHAR Buffer,
    _In_ SIZE_T BufferCount,
    _Out_ PUNICODE_STRING Directory)
{
    NTSTATUS Status;

    Status = RtlStringCchPrintfW(Buffer,
                                 BufferCount,
                                 L"%ls\\system32\\",
                                 SharedUserData->NtSystemRoot);
    if (!NT_SUCCESS(Status))
        Buffer[0] = UNICODE_NULL;

    RtlInitUnicodeString(Directory, Buffer);
    Directory->MaximumLength = Directory->Length + sizeof(UNICODE_NULL);
}

/**
 * @brief Captures a normalized parameter block into one contiguous pool block.
 *
 * @param[in] KernelCapture
 *     Replaces the current directory and runtime data with system values and
 *     drops the console and standard handles of the caller.
 */
static
NTSTATUS
PspCaptureParameters(
    _In_ PRTL_USER_PROCESS_PARAMETERS Source,
    _In_ BOOLEAN Probe,
    _In_ BOOLEAN KernelCapture,
    _Outptr_ PRTL_USER_PROCESS_PARAMETERS *Captured)
{
    UCHAR HeaderBuffer[PSP_PARAMS_HEADER_SIZE];
    PRTL_USER_PROCESS_PARAMETERS Header = (PRTL_USER_PROCESS_PARAMETERS)HeaderBuffer;
    PPSP_PARAMETERS_TAIL HeaderTail = PspParametersTail(HeaderBuffer);
    WCHAR SystemDirectory[PSP_PATH_CHARACTERS];
    UNICODE_STRING CurDir, DllPath, ImagePath, CommandLine;
    UNICODE_STRING WindowTitle, DesktopInfo, ShellInfo, Redirection, RuntimeData;
    PRTL_USER_PROCESS_PARAMETERS Block = NULL;
    PPSP_PARAMETERS_TAIL BlockTail;
    PWSTR SourceEnvironment;
    SIZE_T EnvironmentSize, Total, StringBytes;
    ULONG_PTR TailStart, TailEnd;
    ULONG Flags, Exclusive;
    PUCHAR Cursor;
    NTSTATUS Status;

    *Captured = NULL;

    _SEH2_TRY
    {
        if ((ULONG_PTR)Source & (sizeof(ULONG) - 1))
            ExRaiseDatatypeMisalignment();

        RtlZeroMemory(HeaderBuffer, sizeof(HeaderBuffer));
        if (Probe)
            ProbeForRead(Source, PSP_PARAMS_TAIL_OFFSET, sizeof(ULONG));
        RtlCopyMemory(HeaderBuffer, Source, PSP_PARAMS_TAIL_OFFSET);

        /*
         * Blocks built against the older layout keep string data where the
         * Windows 11 fields live. Read those fields only when nothing of the
         * caller points into that range.
         */
        TailStart = (ULONG_PTR)Source + PSP_PARAMS_TAIL_OFFSET;
        TailEnd = (ULONG_PTR)Source + PSP_PARAMS_HEADER_SIZE;
#define PSP_IN_TAIL(Pointer) \
        ((ULONG_PTR)(Pointer) >= TailStart && (ULONG_PTR)(Pointer) < TailEnd)
        if (!PSP_IN_TAIL(Header->CurrentDirectory.DosPath.Buffer) &&
            !PSP_IN_TAIL(Header->DllPath.Buffer) &&
            !PSP_IN_TAIL(Header->ImagePathName.Buffer) &&
            !PSP_IN_TAIL(Header->CommandLine.Buffer) &&
            !PSP_IN_TAIL(Header->Environment) &&
            !PSP_IN_TAIL(Header->WindowTitle.Buffer) &&
            !PSP_IN_TAIL(Header->DesktopInfo.Buffer) &&
            !PSP_IN_TAIL(Header->ShellInfo.Buffer) &&
            !PSP_IN_TAIL(Header->RuntimeData.Buffer))
        {
            if (Probe)
            {
                ProbeForRead((PUCHAR)Source + PSP_PARAMS_TAIL_OFFSET,
                             PSP_PARAMS_HEADER_SIZE - PSP_PARAMS_TAIL_OFFSET,
                             sizeof(UCHAR));
            }
            RtlCopyMemory(HeaderBuffer + PSP_PARAMS_TAIL_OFFSET,
                          (PUCHAR)Source + PSP_PARAMS_TAIL_OFFSET,
                          PSP_PARAMS_HEADER_SIZE - PSP_PARAMS_TAIL_OFFSET);
        }
#undef PSP_IN_TAIL

        Flags = Header->Flags & ~PSP_PARAMS_STRIPPED_FLAGS;
        if (!(Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED) ||
            (Flags & PSP_PARAMS_BAD_FLAGS))
        {
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
        }

        /* At most one of the exclusive flags */
        Exclusive = Flags & PSP_PARAMS_EXCLUSIVE_FLAGS;
        if (Exclusive & (Exclusive - 1))
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER);

        SourceEnvironment = Header->Environment;
        EnvironmentSize = Header->EnvironmentSize;
        if (EnvironmentSize == 0 || (EnvironmentSize & 1))
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
        if (Probe)
            ProbeForRead(SourceEnvironment, EnvironmentSize, sizeof(UCHAR));

        if (KernelCapture)
        {
            PspGetSystemCurrentDirectory(SystemDirectory,
                                         RTL_NUMBER_OF(SystemDirectory),
                                         &CurDir);
            RtlZeroMemory(&RuntimeData, sizeof(RuntimeData));
        }
        else
        {
            Status = PspCaptureParameterString(&Header->CurrentDirectory.DosPath,
                                               Probe,
                                               &CurDir);
            if (!NT_SUCCESS(Status))
                _SEH2_YIELD(return Status);
            if (CurDir.Length >= PSP_CURDIR_MAXIMUM_LENGTH)
                _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
            CurDir.MaximumLength = PSP_CURDIR_MAXIMUM_LENGTH;

            /* Runtime data is opaque bytes, kept at its exact length */
            RuntimeData = Header->RuntimeData;
            if (RuntimeData.Buffer == NULL)
            {
                if (RuntimeData.Length != 0)
                    _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
                RuntimeData.MaximumLength = 0;
            }
            else
            {
                RuntimeData.MaximumLength = RuntimeData.Length;
                if (Probe)
                    ProbeForRead(RuntimeData.Buffer, RuntimeData.Length, sizeof(UCHAR));
            }
        }

        Status = PspCaptureParameterString(&Header->DllPath, Probe, &DllPath);
        if (NT_SUCCESS(Status))
            Status = PspCaptureParameterString(&Header->ImagePathName, Probe, &ImagePath);
        if (NT_SUCCESS(Status))
            Status = PspCaptureParameterString(&Header->CommandLine, Probe, &CommandLine);
        if (NT_SUCCESS(Status))
            Status = PspCaptureParameterString(&Header->WindowTitle, Probe, &WindowTitle);
        if (NT_SUCCESS(Status))
            Status = PspCaptureParameterString(&Header->DesktopInfo, Probe, &DesktopInfo);
        if (NT_SUCCESS(Status))
            Status = PspCaptureParameterString(&Header->ShellInfo, Probe, &ShellInfo);
        if (NT_SUCCESS(Status))
            Status = PspCaptureParameterString(&HeaderTail->RedirectionDllName, Probe, &Redirection);
        if (!NT_SUCCESS(Status))
            _SEH2_YIELD(return Status);

        StringBytes = (SIZE_T)CurDir.MaximumLength + DllPath.MaximumLength +
                      ImagePath.MaximumLength + CommandLine.MaximumLength +
                      WindowTitle.MaximumLength + DesktopInfo.MaximumLength +
                      ShellInfo.MaximumLength + Redirection.MaximumLength +
                      RuntimeData.MaximumLength;
        Total = ALIGN_UP_BY(PSP_PARAMS_HEADER_SIZE + StringBytes, sizeof(WCHAR));
        if (Total + EnvironmentSize < Total || Total + EnvironmentSize > MAXULONG)
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER);

        Block = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_USE_QUOTA,
                                Total + EnvironmentSize,
                                TAG_PS_PARAMS);
        if (Block == NULL)
            _SEH2_YIELD(return STATUS_INSUFFICIENT_RESOURCES);

        RtlCopyMemory(Block, HeaderBuffer, PSP_PARAMS_HEADER_SIZE);
        BlockTail = PspParametersTail(Block);
        Block->MaximumLength = (ULONG)Total;
        Block->Length = (ULONG)Total;
        Block->Flags = Flags;

        Cursor = (PUCHAR)Block + PSP_PARAMS_HEADER_SIZE;
        PspPlaceParameterString(&CurDir, &Block->CurrentDirectory.DosPath, &Cursor);
        PspPlaceParameterString(&DllPath, &Block->DllPath, &Cursor);
        PspPlaceParameterString(&ImagePath, &Block->ImagePathName, &Cursor);
        PspPlaceParameterString(&CommandLine, &Block->CommandLine, &Cursor);
        PspPlaceParameterString(&WindowTitle, &Block->WindowTitle, &Cursor);
        PspPlaceParameterString(&DesktopInfo, &Block->DesktopInfo, &Cursor);
        PspPlaceParameterString(&ShellInfo, &Block->ShellInfo, &Cursor);
        PspPlaceParameterString(&Redirection, &BlockTail->RedirectionDllName, &Cursor);
        RtlZeroMemory(&BlockTail->HeapPartitionName, sizeof(BlockTail->HeapPartitionName));

        Block->RuntimeData = RuntimeData;
        if (RuntimeData.Buffer != NULL)
        {
            Block->RuntimeData.Buffer = (PWSTR)Cursor;
            RtlCopyMemory(Cursor, RuntimeData.Buffer, RuntimeData.Length);
            Cursor += RuntimeData.Length;
        }

        BlockTail->DefaultThreadpoolCpuSetMasks = NULL;
        BlockTail->DefaultThreadpoolCpuSetMaskCount = 0;

        RtlZeroMemory(Cursor, (PUCHAR)Block + Total - Cursor);
        Cursor = (PUCHAR)Block + Total;
        RtlCopyMemory(Cursor, SourceEnvironment, EnvironmentSize);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        if (Block != NULL)
            ExFreePoolWithTag(Block, 0);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    Status = PspCheckEnvironment((PCWSTR)Cursor, &EnvironmentSize);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Block, 0);
        return Status;
    }

    if (KernelCapture)
    {
        Block->ConsoleHandle = NULL;
        Block->StandardInput = NULL;
        Block->StandardOutput = NULL;
        Block->StandardError = NULL;
    }

    Block->Environment = (PWSTR)Cursor;
    Block->EnvironmentSize = EnvironmentSize;
    BlockTail->EnvironmentVersion = 0;

    *Captured = Block;
    return STATUS_SUCCESS;
}

/**
 * @brief Orders a handle array by signed value, smallest first.
 */
static
VOID
PspSortHandles(
    _Inout_updates_(Count) PHANDLE Handles,
    _In_ ULONG Count)
{
    ULONG Next, Slot;
    HANDLE Moving;

    for (Next = 1; Next < Count; Next++)
    {
        Moving = Handles[Next];
        for (Slot = Next; Slot > 0; Slot--)
        {
            if ((LONG_PTR)Handles[Slot - 1] <= (LONG_PTR)Moving)
                break;
            Handles[Slot] = Handles[Slot - 1];
        }
        Handles[Slot] = Moving;
    }
}

/**
 * @brief Validates the attribute list of NtCreateUserProcess.
 *
 * Output attributes get their return lengths written here, the rest is
 * recorded in the create context.
 */
static
NTSTATUS
PspParseAttributeList(
    _In_ PPS_ATTRIBUTE_LIST AttributeList,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_ PPSP_CREATE_CONTEXT Context)
{
    PPS_ATTRIBUTE Attribute;
    SIZE_T TotalLength, Count, Index;
    ULONG_PTR Number;
    SIZE_T Size;
    ULONG64 Bit;
    ULONG Value32;
    PHANDLE Handles;
    PVOID Buffer;

    if (PreviousMode != KernelMode)
    {
        if ((ULONG_PTR)AttributeList & (sizeof(ULONG) - 1))
            ExRaiseDatatypeMisalignment();
        ProbeForRead(AttributeList, sizeof(SIZE_T), sizeof(ULONG));
    }

    TotalLength = AttributeList->TotalLength;
    if (TotalLength < FIELD_OFFSET(PS_ATTRIBUTE_LIST, Attributes) + sizeof(PS_ATTRIBUTE))
        return STATUS_INVALID_PARAMETER;
    if ((TotalLength - FIELD_OFFSET(PS_ATTRIBUTE_LIST, Attributes)) % sizeof(PS_ATTRIBUTE))
        return STATUS_INVALID_PARAMETER;
    if (PreviousMode != KernelMode)
        ProbeForRead(AttributeList, TotalLength, sizeof(ULONG));

    Count = (TotalLength - FIELD_OFFSET(PS_ATTRIBUTE_LIST, Attributes)) / sizeof(PS_ATTRIBUTE);
    for (Index = 0; Index < Count; Index++)
    {
        Attribute = &AttributeList->Attributes[Index];
        Number = Attribute->Attribute;
        Size = Attribute->Size;

        /* Input attributes have nothing to report back */
        if ((Number & PS_ATTRIBUTE_INPUT) && Attribute->ReturnLength != NULL)
            return STATUS_INVALID_PARAMETER;

        Bit = PspAttributeBit(Number);
        if (Context->Present & Bit)
            return STATUS_INVALID_PARAMETER;
        Context->Present |= Bit;

        switch (Number)
        {
            case PS_ATTRIBUTE_PARENT_PROCESS:
            case PS_ATTRIBUTE_DEBUG_OBJECT:
            case PS_ATTRIBUTE_TOKEN:
                if (Size != sizeof(HANDLE))
                    return STATUS_INVALID_PARAMETER;
                if (Number == PS_ATTRIBUTE_PARENT_PROCESS)
                    Context->ParentProcess = (HANDLE)Attribute->Value;
                else if (Number == PS_ATTRIBUTE_DEBUG_OBJECT)
                    Context->DebugObject = (HANDLE)Attribute->Value;
                else
                    Context->Token = (HANDLE)Attribute->Value;
                break;

            case PS_ATTRIBUTE_CLIENT_ID:
            case PS_ATTRIBUTE_TEB_ADDRESS:
            case PS_ATTRIBUTE_IMAGE_INFO:
                if (Number == PS_ATTRIBUTE_CLIENT_ID && Size != sizeof(CLIENT_ID))
                    return STATUS_INVALID_PARAMETER;
                if (Number == PS_ATTRIBUTE_TEB_ADDRESS && Size != sizeof(PVOID))
                    return STATUS_INVALID_PARAMETER;
                if (Number == PS_ATTRIBUTE_IMAGE_INFO && Size != sizeof(SECTION_IMAGE_INFORMATION))
                    return STATUS_INVALID_PARAMETER;

                if (PreviousMode != KernelMode)
                {
                    ProbeForWrite(Attribute->ValuePtr, Size, sizeof(ULONG));
                    if (Attribute->ReturnLength != NULL)
                        ProbeForWrite(Attribute->ReturnLength, sizeof(SIZE_T), sizeof(ULONG));
                }

                if (Number == PS_ATTRIBUTE_CLIENT_ID)
                    Context->ClientId = Attribute->ValuePtr;
                else if (Number == PS_ATTRIBUTE_TEB_ADDRESS)
                    Context->TebAddress = Attribute->ValuePtr;
                else
                    Context->ImageInfo = Attribute->ValuePtr;

                if (Attribute->ReturnLength != NULL)
                    *Attribute->ReturnLength = Size;
                break;

            case PS_ATTRIBUTE_IMAGE_NAME:
                if (Size == 0 || (Size & 1) || Size > MAXUSHORT)
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, Size, sizeof(UCHAR));

                Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_USE_QUOTA,
                                         Size,
                                         TAG_PS_CREATE);
                if (Buffer == NULL)
                    return STATUS_INSUFFICIENT_RESOURCES;

                Context->ImageName.Buffer = Buffer;
                Context->ImageName.Length = (USHORT)Size;
                Context->ImageName.MaximumLength = (USHORT)Size;
                RtlCopyMemory(Buffer, Attribute->ValuePtr, Size);
                break;

            case PS_ATTRIBUTE_MEMORY_RESERVE:
                if (Size == 0 || (Size % (2 * sizeof(PVOID))))
                    return STATUS_INVALID_PARAMETER;
                break;

            case PS_ATTRIBUTE_PRIORITY_CLASS:
                if (Size != sizeof(UCHAR))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, sizeof(UCHAR), sizeof(UCHAR));
                Context->PriorityClass = *(PUCHAR)Attribute->ValuePtr;
                break;

            case PS_ATTRIBUTE_ERROR_MODE:
                if (Size != sizeof(ULONG))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, sizeof(ULONG), sizeof(ULONG));
                Context->ErrorMode = *(PULONG)Attribute->ValuePtr;
                break;

            case PS_ATTRIBUTE_STD_HANDLE_INFO:
            {
                PS_STD_HANDLE_INFO Info;

                if (Size != sizeof(PS_STD_HANDLE_INFO))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, sizeof(Info), sizeof(ULONG));
                Info = *(PPS_STD_HANDLE_INFO)Attribute->ValuePtr;

                if (Info.PseudoHandleMask != 0)
                    return STATUS_NOT_SUPPORTED;
                if (Info.StdHandleState >= PsMaxStdHandleStates)
                    return STATUS_INVALID_PARAMETER;

                Context->StdHandleState = Info.StdHandleState;
                if (Info.StdHandleState == PsRequestDuplicate)
                    Context->StdHandleSubsystem = Info.StdHandleSubsystemType;
                break;
            }

            case PS_ATTRIBUTE_HANDLE_LIST:
            case PS_ATTRIBUTE_JOB_LIST:
            {
                PHANDLE Source = Attribute->ValuePtr;

                if (Size == 0 || (Size % sizeof(HANDLE)) || Size > MAXULONG)
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Source, Size, sizeof(ULONG));

                Handles = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_USE_QUOTA,
                                          Size,
                                          TAG_PS_CREATE);
                if (Handles == NULL)
                    return STATUS_INSUFFICIENT_RESOURCES;
                if (Number == PS_ATTRIBUTE_HANDLE_LIST)
                {
                    Context->InheritHandles = Handles;
                    Context->InheritCount = (ULONG)(Size / sizeof(HANDLE));
                }
                else
                {
                    Context->JobHandles = Handles;
                    Context->JobCount = (ULONG)(Size / sizeof(HANDLE));
                }
                RtlCopyMemory(Handles, Source, Size);
                break;
            }

            case PS_ATTRIBUTE_PREFERRED_NODE:
                if (Size != sizeof(USHORT))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, sizeof(USHORT), sizeof(USHORT));
                if (*(PUSHORT)Attribute->ValuePtr >= KeNumberNodes)
                    return STATUS_INVALID_PARAMETER;
                break;

            case PS_ATTRIBUTE_MITIGATION_OPTIONS:
            case PsAttributeValue(PsAttributeMitigationAuditOptions, FALSE, TRUE, FALSE):
                if (Size > 3 * sizeof(ULONG64))
                    return STATUS_INVALID_PARAMETER;
                break;

            case PS_ATTRIBUTE_CHILD_PROCESS_POLICY:
            case PsAttributeValue(PsAttributeAllApplicationPackagesPolicy, FALSE, TRUE, FALSE):
            case PsAttributeValue(PsAttributeDesktopAppPolicy, FALSE, TRUE, FALSE):
                if (Size != sizeof(ULONG))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, Size, sizeof(ULONG));
                Value32 = *(PULONG)Attribute->ValuePtr;
                if (Number == PS_ATTRIBUTE_CHILD_PROCESS_POLICY)
                    Context->ChildPolicy = Value32;
                else if (Number == PsAttributeValue(PsAttributeDesktopAppPolicy, FALSE, TRUE, FALSE) &&
                         (Value32 & 3) == 3)
                    return STATUS_INVALID_PARAMETER;
                break;

            case PsAttributeValue(PsAttributeComponentFilter, FALSE, TRUE, FALSE):
                if (Size != sizeof(ULONG))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, sizeof(ULONG), sizeof(ULONG));
                Value32 = *(PULONG)Attribute->ValuePtr;
                if (Value32 & ~1UL)
                    return STATUS_INVALID_PARAMETER;
                break;

            case PsAttributeValue(PsAttributeWin32kFilter, FALSE, TRUE, FALSE):
            {
                ULONG Filter[2];

                if (Size != sizeof(Filter))
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, sizeof(Filter), sizeof(ULONG));
                RtlCopyMemory(Filter, Attribute->ValuePtr, sizeof(Filter));

                /* Flags must ask for something and the level is 1 through 6 */
                if (!(Filter[0] & 3) || Filter[1] - 1 > 5)
                    return STATUS_INVALID_PARAMETER;
                break;
            }

            case PsAttributeValue(PsAttributeSafeOpenPromptOriginClaim, FALSE, TRUE, FALSE):
                if (Size != 524)
                    return STATUS_INVALID_PARAMETER;
                if (PreviousMode != KernelMode)
                    ProbeForRead(Attribute->ValuePtr, Size, sizeof(UCHAR));
                if (*(ULONG UNALIGNED *)Attribute->ValuePtr & 0x40)
                    return STATUS_INVALID_PARAMETER;
                break;

            case PsAttributeValue(PsAttributeBnoIsolation, FALSE, TRUE, FALSE):
                if (Size != 5 * sizeof(PVOID))
                    return STATUS_INVALID_PARAMETER;
                break;

            case PS_ATTRIBUTE_PROTECTION_LEVEL:
            case PsAttributeValue(PsAttributeChpe, FALSE, TRUE, TRUE):
                if (Size != sizeof(UCHAR))
                    return STATUS_INVALID_PARAMETER;
                break;

            case PS_ATTRIBUTE_MACHINE_TYPE:
                if (Size != sizeof(USHORT))
                    return STATUS_INVALID_PARAMETER;
                break;

            case PsAttributeValue(PsAttributeSecureProcess, FALSE, TRUE, FALSE):
                if (Size == 0 || (Size % sizeof(ULONG64)) || Size > 0x88)
                    return STATUS_INVALID_PARAMETER;

                /* Trustlets need a secure kernel */
                return STATUS_NOT_SUPPORTED;

            default:
                /* Thread attributes such as affinity only belong to NtCreateThreadEx */
                return STATUS_INVALID_PARAMETER;
        }
    }

    if (Context->InheritHandles != NULL)
    {
        /* Ordered so the handle table copy can walk it once; kernel handles sort first */
        PspSortHandles(Context->InheritHandles, Context->InheritCount);
        if ((LONG_PTR)Context->InheritHandles[0] < 0)
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Writes the outcome of NtCreateUserProcess to the caller's create info.
 *
 * Output data is only written when the caller asked for it at entry; the
 * state is written last, and not at all when handing out a handle fails.
 */
static
NTSTATUS
PspReportCreateState(
    _In_ PPS_CREATE_INFO CreateInfo,
    _In_ BOOLEAN WriteOutput,
    _In_ PS_CREATE_STATE State,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_opt_ PHANDLE FileHandle,
    _Inout_opt_ PHANDLE SectionHandle,
    _In_opt_ PEPROCESS Process,
    _In_opt_ PVOID UserParameters,
    _In_ ULONG ParameterFlags,
    _In_ USHORT DllCharacteristics)
{
    HANDLE Handed[2] = { NULL, NULL };
    PHANDLE Owned[2] = { FileHandle, SectionHandle };
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    if (WriteOutput && (State == PsCreateFailOnSectionCreate || State == PsCreateSuccess))
    {
        /* User callers get copies in their own table, kernel callers take ours */
        for (Index = 0; Index < RTL_NUMBER_OF(Owned); Index++)
        {
            if (Owned[Index] == NULL || *Owned[Index] == NULL)
                continue;

            if (PreviousMode != KernelMode)
            {
                /* The source is a kernel handle opened by NtCreateUserProcess. */
                Status = ObDuplicateObject(CurrentProcess,
                                           *Owned[Index],
                                           CurrentProcess,
                                           &Handed[Index],
                                           0,
                                           0,
                                           DUPLICATE_SAME_ACCESS,
                                           KernelMode);
                if (!NT_SUCCESS(Status))
                    break;
            }
            else
            {
                Handed[Index] = *Owned[Index];
                *Owned[Index] = NULL;
            }
        }
    }

    _SEH2_TRY
    {
        if (NT_SUCCESS(Status) && WriteOutput)
        {
            if (State == PsCreateFailOnSectionCreate)
            {
                CreateInfo->FailSection.FileHandle = Handed[0];
            }
            else if (State == PsCreateFailExeFormat)
            {
                CreateInfo->ExeFormat.DllCharacteristics = DllCharacteristics;
            }
            else if (State == PsCreateSuccess)
            {
                CreateInfo->SuccessState.OutputFlags = 0;
                CreateInfo->SuccessState.FileHandle = Handed[0];
                CreateInfo->SuccessState.SectionHandle = Handed[1];
                CreateInfo->SuccessState.UserProcessParametersNative = (ULONG64)(ULONG_PTR)UserParameters;
                CreateInfo->SuccessState.UserProcessParametersWow64 = 0;
                CreateInfo->SuccessState.CurrentParameterFlags = ParameterFlags;
                CreateInfo->SuccessState.PebAddressNative = (ULONG64)(ULONG_PTR)Process->Peb;
                CreateInfo->SuccessState.PebAddressWow64 = 0;
            }
        }

        if (NT_SUCCESS(Status))
            CreateInfo->State = State;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        for (Index = 0; Index < RTL_NUMBER_OF(Handed); Index++)
        {
            if (Handed[Index] != NULL)
                ObCloseHandle(Handed[Index], PreviousMode);
        }
    }

    return Status;
}

/**
 * @brief Duplicates one handle of the parameter block into the new process.
 */
static
NTSTATUS
PspInheritParameterHandle(
    _In_ PEPROCESS Parent,
    _In_ PEPROCESS Process,
    _In_ HANDLE SourceHandle,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PHANDLE NewHandle)
{
    *NewHandle = NULL;
    return ObDuplicateObject(Parent,
                             SourceHandle,
                             Process,
                             NewHandle,
                             0,
                             0,
                             DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES,
                             PreviousMode);
}

/**
 * @brief Reads the standard handles of the parent's own parameter block.
 */
static
NTSTATUS
PspReadParentStandardHandles(
    _In_ PEPROCESS Parent,
    _Out_writes_(3) PHANDLE Handles)
{
    PRTL_USER_PROCESS_PARAMETERS ParentParams;
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    Handles[0] = Handles[1] = Handles[2] = NULL;
    if (Parent->Peb == NULL)
        return STATUS_SUCCESS;

    if (Parent != PsGetCurrentProcess())
    {
        KeStackAttachProcess(&Parent->Pcb, &ApcState);
        Attached = TRUE;
    }

    _SEH2_TRY
    {
        ParentParams = Parent->Peb->ProcessParameters;
        if (ParentParams != NULL)
        {
            ProbeForRead(&ParentParams->StandardInput, 3 * sizeof(HANDLE), sizeof(ULONG));
            Handles[0] = ParentParams->StandardInput;
            Handles[1] = ParentParams->StandardOutput;
            Handles[2] = ParentParams->StandardError;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (Attached)
        KeUnstackDetachProcess(&ApcState);

    return Status;
}

/**
 * @brief Hands the console and standard handles to the new process and
 *        copies the parameter block into it.
 */
static
NTSTATUS
PspPushParameters(
    _In_ PEPROCESS Parent,
    _In_ PEPROCESS Process,
    _In_ PRTL_USER_PROCESS_PARAMETERS Params,
    _In_ PPSP_CREATE_CONTEXT Context,
    _In_ ULONG ImageSubsystem,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PVOID *UserParameters)
{
    PPSP_PARAMETERS_TAIL Tail = PspParametersTail(Params);
    HANDLE ParentHandles[3];
    PHANDLE Fields[3];
    PHANDLE Source = NULL;
    BOOLEAN OwnHandles = FALSE;
    HANDLE NewHandle;
    KAPC_STATE ApcState;
    PVOID Base = NULL;
    SIZE_T RegionSize, CopySize;
    LONG_PTR Delta;
    ULONG Index;
    NTSTATUS Status;

    *UserParameters = NULL;
    Fields[0] = &Params->StandardInput;
    Fields[1] = &Params->StandardOutput;
    Fields[2] = &Params->StandardError;

    if (Context->StdHandleState == PsRequestDuplicate)
    {
        if (ImageSubsystem == Context->StdHandleSubsystem)
        {
            Status = PspReadParentStandardHandles(Parent, ParentHandles);
            if (!NT_SUCCESS(Status))
                return Status;
            Source = ParentHandles;
        }
    }
    else if (Context->StdHandleState == PsAlwaysDuplicate)
    {
        ParentHandles[0] = Params->StandardInput;
        ParentHandles[1] = Params->StandardOutput;
        ParentHandles[2] = Params->StandardError;
        Source = ParentHandles;
        OwnHandles = TRUE;
    }

    /* Console programs get their own reference to the console */
    if (ImageSubsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI &&
        (LONG)(LONG_PTR)Params->ConsoleHandle > 0)
    {
        Status = PspInheritParameterHandle(Parent,
                                           Process,
                                           Params->ConsoleHandle,
                                           PreviousMode,
                                           &NewHandle);
        if (NT_SUCCESS(Status))
            Params->ConsoleHandle = NewHandle;
    }

    if (Source != NULL)
    {
        for (Index = 0; Index < RTL_NUMBER_OF(Fields); Index++)
        {
            if (Source[Index] == NULL)
                continue;

            if ((LONG)(LONG_PTR)Source[Index] < 0)
            {
                Status = STATUS_INVALID_HANDLE;
            }
            else
            {
                Status = PspInheritParameterHandle(Parent,
                                                   Process,
                                                   Source[Index],
                                                   PreviousMode,
                                                   &NewHandle);
            }

            if (NT_SUCCESS(Status))
                *Fields[Index] = NewHandle;
            else if (OwnHandles)
                return Status;
        }
    }

    CopySize = Params->MaximumLength + Params->EnvironmentSize;
    RegionSize = CopySize;
    if (!(Params->Flags & PSP_PARAMS_EXCLUSIVE_FLAGS) && RegionSize < PSP_PARAMS_MINIMUM_REGION)
        RegionSize = PSP_PARAMS_MINIMUM_REGION;

    KeStackAttachProcess(&Process->Pcb, &ApcState);

    Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                     &Base,
                                     0,
                                     &RegionSize,
                                     MEM_COMMIT | MEM_RESERVE,
                                     PAGE_READWRITE);
    if (NT_SUCCESS(Status))
    {
        /* Every pointer of the block moves with it */
        Delta = (PUCHAR)Base - (PUCHAR)Params;
#define PSP_REBASE(Field) \
        if ((Field) != NULL) (Field) = (PVOID)((PUCHAR)(Field) + Delta)
        PSP_REBASE(Params->CurrentDirectory.DosPath.Buffer);
        PSP_REBASE(Params->DllPath.Buffer);
        PSP_REBASE(Params->ImagePathName.Buffer);
        PSP_REBASE(Params->CommandLine.Buffer);
        PSP_REBASE(Params->Environment);
        PSP_REBASE(Params->WindowTitle.Buffer);
        PSP_REBASE(Params->DesktopInfo.Buffer);
        PSP_REBASE(Params->ShellInfo.Buffer);
        PSP_REBASE(Params->RuntimeData.Buffer);
        PSP_REBASE(Tail->RedirectionDllName.Buffer);
        PSP_REBASE(Tail->HeapPartitionName.Buffer);
        PSP_REBASE(Tail->DefaultThreadpoolCpuSetMasks);
#undef PSP_REBASE

        _SEH2_TRY
        {
            RtlCopyMemory(Base, Params, CopySize);
            Process->Peb->ProcessParameters = Base;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    KeUnstackDetachProcess(&ApcState);

    if (NT_SUCCESS(Status))
        *UserParameters = Base;

    return Status;
}

/**
 * @brief Reserves and commits the initial thread stack in the new process.
 */
static
NTSTATUS
PspCreateInitialStack(
    _In_ PEPROCESS Process,
    _In_ PSECTION_IMAGE_INFORMATION ImageInfo,
    _Out_ PINITIAL_TEB InitialTeb)
{
    SIZE_T Reserve, Commit, GuardSize, FreeSize;
    ULONG_PTR Stack;
    ULONG OldProtect;
    BOOLEAN UseGuard;
    KAPC_STATE ApcState;
    NTSTATUS Status;

    RtlZeroMemory(InitialTeb, sizeof(*InitialTeb));

    Reserve = max(ImageInfo->MaximumStackSize, PSP_MINIMUM_STACK_RESERVE);
    Commit = ImageInfo->CommittedStackSize;
    if (Commit == 0)
        Commit = PAGE_SIZE;
    if (Commit >= Reserve)
        Reserve = ROUND_UP(Commit, 1024 * 1024);

    Commit = ROUND_UP(Commit, PAGE_SIZE);
    Reserve = ROUND_UP(Reserve, MM_ALLOCATION_GRANULARITY);

    KeStackAttachProcess(&Process->Pcb, &ApcState);

    Stack = 0;
    Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                     (PVOID*)&Stack,
                                     ImageInfo->ZeroBits,
                                     &Reserve,
                                     MEM_RESERVE,
                                     PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        goto Exit;

    InitialTeb->AllocatedStackBase = (PVOID)Stack;
    InitialTeb->StackBase = (PVOID)(Stack + Reserve);

    /* Commit from the top, with a guard page below when it fits */
    Stack += Reserve - Commit;
    UseGuard = (Reserve >= Commit + PAGE_SIZE);
    if (UseGuard)
    {
        Stack -= PAGE_SIZE;
        Commit += PAGE_SIZE;
    }

    Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                     (PVOID*)&Stack,
                                     0,
                                     &Commit,
                                     MEM_COMMIT,
                                     PAGE_READWRITE);
    if (NT_SUCCESS(Status) && UseGuard)
    {
        GuardSize = PAGE_SIZE;
        Status = ZwProtectVirtualMemory(NtCurrentProcess(),
                                        (PVOID*)&Stack,
                                        &GuardSize,
                                        PAGE_GUARD | PAGE_READWRITE,
                                        &OldProtect);
        Stack += GuardSize;
    }

    if (!NT_SUCCESS(Status))
    {
        FreeSize = 0;
        ZwFreeVirtualMemory(NtCurrentProcess(),
                            &InitialTeb->AllocatedStackBase,
                            &FreeSize,
                            MEM_RELEASE);
        RtlZeroMemory(InitialTeb, sizeof(*InitialTeb));
        goto Exit;
    }

    InitialTeb->StackLimit = (PVOID)Stack;

Exit:
    KeUnstackDetachProcess(&ApcState);
    return Status;
}

/**
 * @brief Releases a stack made by PspCreateInitialStack.
 */
static
VOID
PspFreeInitialStack(
    _In_ PEPROCESS Process,
    _In_ PINITIAL_TEB InitialTeb)
{
    KAPC_STATE ApcState;
    SIZE_T FreeSize = 0;

    if (InitialTeb->AllocatedStackBase == NULL)
        return;

    KeStackAttachProcess(&Process->Pcb, &ApcState);
    ZwFreeVirtualMemory(NtCurrentProcess(),
                        &InitialTeb->AllocatedStackBase,
                        &FreeSize,
                        MEM_RELEASE);
    KeUnstackDetachProcess(&ApcState);
}

/**
 * @brief Builds the user context of the first thread.
 *
 * The thread enters RtlUserThreadStart with the image entry point and the
 * PEB as arguments.
 */
static
NTSTATUS
PspBuildInitialContext(
    _In_ PEPROCESS Process,
    _In_ PSECTION_IMAGE_INFORMATION ImageInfo,
    _In_ PINITIAL_TEB InitialTeb,
    _Out_ PCONTEXT Context)
{
#if defined(_M_AMD64)
    ULONG Seed;
    ULONG_PTR Offset;

    RtlZeroMemory(Context, sizeof(*Context));

    /* Shift the first frame by a random number of 16 byte slots */
    Seed = (ULONG)KeQueryInterruptTime();
    Offset = (RtlRandomEx(&Seed) % PSP_STACK_RANDOM_SLOTS) * 16;

    Context->ContextFlags = CONTEXT_FULL;
    Context->Rip = (ULONG64)PspUserThreadStartRoutine;
    Context->Rcx = (ULONG64)ImageInfo->TransferAddress;
    Context->Rdx = (ULONG64)Process->Peb;
    Context->Rax = (ULONG64)ImageInfo->TransferAddress;

    /* The kernel carves the home space below this itself */
    Context->Rsp = (ULONG64)InitialTeb->StackBase - Offset;

    Context->SegCs = KGDT64_R3_CODE | RPL_MASK;
    Context->SegDs = KGDT64_R3_DATA | RPL_MASK;
    Context->SegEs = KGDT64_R3_DATA | RPL_MASK;
    Context->SegFs = KGDT64_R3_CMTEB | RPL_MASK;
    Context->SegGs = KGDT64_R3_DATA | RPL_MASK;
    Context->SegSs = KGDT64_R3_DATA | RPL_MASK;
    Context->EFlags = EFLAGS_INTERRUPT_MASK;
    Context->MxCsr = INITIAL_MXCSR;
    Context->FltSave.ControlWord = 0x27F;
    Context->FltSave.MxCsr = INITIAL_MXCSR;
    return STATUS_SUCCESS;
#elif defined(_M_IX86)
    KAPC_STATE ApcState;
    PULONG Frame = (PULONG)InitialTeb->StackBase - 3;
    NTSTATUS Status = STATUS_SUCCESS;

    KeStackAttachProcess(&Process->Pcb, &ApcState);
    _SEH2_TRY
    {
        Frame[0] = 0;
        Frame[1] = (ULONG_PTR)ImageInfo->TransferAddress;
        Frame[2] = (ULONG_PTR)Process->Peb;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    KeUnstackDetachProcess(&ApcState);

    RtlZeroMemory(Context, sizeof(*Context));
    Context->ContextFlags = CONTEXT_FULL;
    Context->Eax = (ULONG_PTR)ImageInfo->TransferAddress;
    Context->Ebx = (ULONG_PTR)Process->Peb;
    Context->Eip = (ULONG_PTR)PspUserThreadStartRoutine;
    Context->Esp = (ULONG_PTR)Frame;
    Context->SegCs = KGDT_R3_CODE | RPL_MASK;
    Context->SegDs = Context->SegEs = Context->SegSs = KGDT_R3_DATA | RPL_MASK;
    Context->SegFs = KGDT_R3_TEB | RPL_MASK;
    Context->EFlags = EFLAGS_INTERRUPT_MASK;
    return Status;
#else
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(ImageInfo);
    UNREFERENCED_PARAMETER(InitialTeb);
    RtlZeroMemory(Context, sizeof(*Context));
    return STATUS_NOT_SUPPORTED;
#endif
}

/**
 * @brief Applies the priority class asked for through the attribute list.
 */
static
VOID
PspApplyPriorityClass(
    _In_ PEPROCESS Process,
    _In_ UCHAR PriorityClass,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    if (PriorityClass == PROCESS_PRIORITY_CLASS_INVALID ||
        PriorityClass > PROCESS_PRIORITY_CLASS_ABOVE_NORMAL)
    {
        return;
    }

    /* Realtime without the privilege falls back to high */
    if (PriorityClass == PROCESS_PRIORITY_CLASS_REALTIME &&
        !SeSinglePrivilegeCheck(SeIncreaseBasePriorityPrivilege, PreviousMode))
    {
        PriorityClass = PROCESS_PRIORITY_CLASS_HIGH;
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);
    Process->PriorityClass = PspJobPriorityClass(Process->Job, PriorityClass);
    PspSetProcessPriorityAndQuantum(Process, PsProcessPriorityBackground);
    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();
}

/* PUBLIC FUNCTIONS **********************************************************/

/**
 * @brief Captures a user mode parameter block for a process the kernel creates.
 *
 * The result points into one pool block the caller frees with
 * ExFreePoolWithTag. The current directory becomes the system directory,
 * runtime data is dropped and no console or standard handle is kept.
 */
NTSTATUS
NTAPI
PsCaptureUserProcessParameters(
    _Outptr_ PRTL_USER_PROCESS_PARAMETERS *CapturedParameters,
    _In_ PRTL_USER_PROCESS_PARAMETERS UserParameters)
{
    PAGED_CODE();

    return PspCaptureParameters(UserParameters, TRUE, TRUE, CapturedParameters);
}

NTSTATUS
NTAPI
NtCreateUserProcess(
    _Out_ PHANDLE ProcessHandle,
    _Out_ PHANDLE ThreadHandle,
    _In_ ACCESS_MASK ProcessDesiredAccess,
    _In_ ACCESS_MASK ThreadDesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ProcessObjectAttributes,
    _In_opt_ POBJECT_ATTRIBUTES ThreadObjectAttributes,
    _In_ ULONG ProcessFlags,
    _In_ ULONG ThreadFlags,
    _In_opt_ struct _RTL_USER_PROCESS_PARAMETERS *ProcessParameters,
    _Inout_ PPS_CREATE_INFO CreateInfo,
    _In_opt_ PPS_ATTRIBUTE_LIST AttributeList)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PSP_CREATE_CONTEXT Context;
    BOOLEAN WriteOutput = FALSE;
    ULONG AdditionalAccess = 0;
    USHORT ProhibitedCharacteristics = 0;
    PEPROCESS Parent = NULL, Process = NULL;
    PETHREAD Thread;
    PACCESS_TOKEN Token = NULL;
    PDEBUG_OBJECT DebugObject = NULL;
    PEJOB *Jobs = NULL;
    PSECTION SectionObject = NULL;
    PRTL_USER_PROCESS_PARAMETERS Params = NULL;
    PVOID UserParameters = NULL;
    HANDLE FileHandle = NULL, SectionHandle = NULL;
    HANDLE hProcess = NULL, hThread = NULL;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    SECTION_IMAGE_INFORMATION ImageInfo;
    INITIAL_TEB InitialTeb;
    CONTEXT ThreadContext;
    CLIENT_ID ClientId;
    BOOLEAN Suspended;
    BOOLEAN OwnSecurity = FALSE;
    ULONG Index;
    NTSTATUS Status;

    PAGED_CODE();

    if ((ProcessFlags & PSP_CREATE_PROCESS_BAD_FLAGS) ||
        (ThreadFlags & ~THREAD_CREATE_FLAGS_CREATE_SUSPENDED))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Breaking away from a job cannot be both optional and forced */
    if ((ProcessFlags & (PROCESS_CREATE_FLAGS_AUXILIARY_PROCESS | PROCESS_CREATE_FLAGS_FORCE_BREAKAWAY)) ==
        (PROCESS_CREATE_FLAGS_AUXILIARY_PROCESS | PROCESS_CREATE_FLAGS_FORCE_BREAKAWAY))
    {
        return STATUS_INVALID_PARAMETER_MIX;
    }

    RtlZeroMemory(&Context, sizeof(Context));
    RtlZeroMemory(&InitialTeb, sizeof(InitialTeb));

    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            ProbeForWriteHandle(ProcessHandle);
            ProbeForWriteHandle(ThreadHandle);
        }

        if (AttributeList != NULL)
            Status = PspParseAttributeList(AttributeList, PreviousMode, &Context);

        if (NT_SUCCESS(Status))
        {
            if (PreviousMode != KernelMode)
            {
                if ((ULONG_PTR)CreateInfo & (sizeof(ULONG) - 1))
                    ExRaiseDatatypeMisalignment();
                ProbeForWrite(CreateInfo, sizeof(*CreateInfo), sizeof(ULONG));
            }

            if (CreateInfo->Size != sizeof(*CreateInfo) ||
                CreateInfo->State != PsCreateInitialState)
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            else
            {
                WriteOutput = CreateInfo->InitState.WriteOutputOnExit;
                AdditionalAccess = CreateInfo->InitState.AdditionalFileAccess;
                ProhibitedCharacteristics = CreateInfo->InitState.ProhibitedImageCharacteristics;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /* A handle list only means something when handles are inherited */
    if ((Context.Present & PspAttributeBit(PS_ATTRIBUTE_HANDLE_LIST)) &&
        !(ProcessFlags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    /* A protection level needs a protected process and that needs signing */
    if ((Context.Present & PspAttributeBit(PS_ATTRIBUTE_PROTECTION_LEVEL)) &&
        !(ProcessFlags & PROCESS_CREATE_FLAGS_PROTECTED_PROCESS))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }
    if (ProcessFlags & PROCESS_CREATE_FLAGS_PROTECTED_PROCESS)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (Context.ParentProcess != NULL)
    {
        Status = ObReferenceObjectByHandle(Context.ParentProcess,
                                           PROCESS_CREATE_PROCESS,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Parent,
                                           NULL);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    else
    {
        Parent = PsGetCurrentProcess();
        ObReferenceObject(Parent);
    }

    /* Forking the parent without an image is not supported */
    if (Context.ImageName.Buffer == NULL)
    {
        Status = (ProcessParameters == NULL) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }
    if (ProcessParameters == NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Context.Present & PspAttributeBit(PS_ATTRIBUTE_TOKEN))
    {
        Status = ObReferenceObjectByHandle(Context.Token,
                                           TOKEN_ASSIGN_PRIMARY,
                                           SeTokenObjectType,
                                           PreviousMode,
                                           &Token,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            Token = NULL;
            goto Cleanup;
        }

        Status = PspCheckPrimaryToken(Token, PreviousMode);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    if (Context.DebugObject != NULL)
    {
        Status = ObReferenceObjectByHandle(Context.DebugObject,
                                           DEBUG_OBJECT_ADD_REMOVE_PROCESS,
                                           DbgkDebugObjectType,
                                           PreviousMode,
                                           (PVOID*)&DebugObject,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DebugObject = NULL;
            goto Cleanup;
        }
    }

    if (Context.JobCount != 0)
    {
        Jobs = ExAllocatePoolZero(PagedPool, Context.JobCount * sizeof(*Jobs), TAG_PS_CREATE);
        if (Jobs == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Cleanup;
        }

        for (Index = 0; Index < Context.JobCount; Index++)
        {
            Status = ObReferenceObjectByHandle(Context.JobHandles[Index],
                                               JOB_OBJECT_ASSIGN_PROCESS,
                                               PsJobType,
                                               PreviousMode,
                                               (PVOID*)&Jobs[Index],
                                               NULL);
            if (!NT_SUCCESS(Status))
            {
                Jobs[Index] = NULL;
                goto Cleanup;
            }
        }
    }

    /* Open the image the way the loader will read it */
    InitializeObjectAttributes(&ObjectAttributes,
                               &Context.ImageName,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE |
                               ((PreviousMode != KernelMode) ? OBJ_FORCE_ACCESS_CHECK : 0),
                               NULL,
                               NULL);
    Status = ZwCreateFile(&FileHandle,
                          SYNCHRONIZE | FILE_EXECUTE | AdditionalAccess,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_DELETE,
                          FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status) && AdditionalAccess != 0)
    {
        Status = ZwCreateFile(&FileHandle,
                              SYNCHRONIZE | FILE_EXECUTE,
                              &ObjectAttributes,
                              &IoStatusBlock,
                              NULL,
                              FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ | FILE_SHARE_DELETE,
                              FILE_OPEN,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                              NULL,
                              0);
    }
    if (!NT_SUCCESS(Status))
    {
        FileHandle = NULL;
        PspReportCreateState(CreateInfo, WriteOutput, PsCreateFailOnFileOpen,
                             PreviousMode, NULL, NULL, NULL, NULL, 0, 0);
        goto Cleanup;
    }

    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateSection(&SectionHandle,
                             SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_EXECUTE,
                             &ObjectAttributes,
                             NULL,
                             PAGE_EXECUTE,
                             SEC_IMAGE,
                             FileHandle);
    if (!NT_SUCCESS(Status))
    {
        SectionHandle = NULL;
        PspReportCreateState(CreateInfo, WriteOutput, PsCreateFailOnSectionCreate,
                             PreviousMode, &FileHandle, NULL, NULL, NULL, 0, 0);
        goto Cleanup;
    }

    Status = ZwQuerySection(SectionHandle,
                            SectionImageInformation,
                            &ImageInfo,
                            sizeof(ImageInfo),
                            NULL);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    if (ImageInfo.ImageCharacteristics & ProhibitedCharacteristics)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        PspReportCreateState(CreateInfo, WriteOutput, PsCreateFailExeFormat,
                             PreviousMode, NULL, NULL, NULL, NULL, 0,
                             ImageInfo.DllCharacteristics);
        goto Cleanup;
    }

    if (ImageInfo.Machine != PSP_NATIVE_MACHINE)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        PspReportCreateState(CreateInfo, WriteOutput, PsCreateFailMachineMismatch,
                             PreviousMode, NULL, NULL, NULL, NULL, 0, 0);
        goto Cleanup;
    }

    if (PspUserThreadStartRoutine == NULL)
    {
        Status = STATUS_PROCEDURE_NOT_FOUND;
        goto Cleanup;
    }

    Status = ObReferenceObjectByHandle(SectionHandle,
                                       SECTION_MAP_EXECUTE,
                                       MmSectionObjectType,
                                       KernelMode,
                                       (PVOID*)&SectionObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        SectionObject = NULL;
        goto Cleanup;
    }

    Status = PspCaptureParameters(ProcessParameters,
                                  PreviousMode != KernelMode,
                                  FALSE,
                                  &Params);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /* The core consumes the section and debug object references */
    Status = PspCreateProcessCore(&hProcess,
                                  ProcessDesiredAccess,
                                  ProcessObjectAttributes,
                                  Parent,
                                  ProcessFlags & PROCESS_CREATE_FLAGS_LEGAL_MASK,
                                  SectionObject,
                                  DebugObject,
                                  NULL,
                                  Token,
                                  Context.ChildPolicy,
                                  Context.InheritHandles,
                                  Context.InheritCount,
                                  &Process,
                                  &OwnSecurity);
    SectionObject = NULL;
    DebugObject = NULL;
    if (!NT_SUCCESS(Status))
    {
        Process = NULL;
        goto Cleanup;
    }

    if (Context.Present & PspAttributeBit(PS_ATTRIBUTE_ERROR_MODE))
        Process->DefaultHardErrorProcessing = Context.ErrorMode;
    if (Context.Present & PspAttributeBit(PS_ATTRIBUTE_PRIORITY_CLASS))
        PspApplyPriorityClass(Process, Context.PriorityClass, PreviousMode);

    for (Index = 0; Index < Context.JobCount; Index++)
    {
        if (Jobs[Index]->SessionId != PsGetProcessSessionId(Process))
        {
            Status = STATUS_ACCESS_DENIED;
            goto Fail;
        }
        Status = PspAssignProcessToJob(Process, Jobs[Index]);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Status = PspPushParameters(Parent,
                               Process,
                               Params,
                               &Context,
                               ImageInfo.SubSystemType,
                               PreviousMode,
                               &UserParameters);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = PspCreateInitialStack(Process, &ImageInfo, &InitialTeb);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = PspBuildInitialContext(Process, &ImageInfo, &InitialTeb, &ThreadContext);
    if (!NT_SUCCESS(Status))
    {
        PspFreeInitialStack(Process, &InitialTeb);
        goto Fail;
    }

    Suspended = (ThreadFlags & THREAD_CREATE_FLAGS_CREATE_SUSPENDED) ||
                (ProcessFlags & PROCESS_CREATE_FLAGS_SUSPENDED);
    Status = PspCreateThread(&hThread,
                             ThreadDesiredAccess,
                             ThreadObjectAttributes,
                             NULL,
                             Process,
                             &ClientId,
                             &ThreadContext,
                             &InitialTeb,
                             Suspended,
                             NULL,
                             NULL,
                             OwnSecurity);
    if (!NT_SUCCESS(Status))
    {
        hThread = NULL;
        PspFreeInitialStack(Process, &InitialTeb);
        goto Fail;
    }

    _SEH2_TRY
    {
        if (Context.ClientId != NULL)
            *Context.ClientId = ClientId;

        if (Context.TebAddress != NULL)
        {
            *Context.TebAddress = NULL;
            if (NT_SUCCESS(PsLookupThreadByThreadId(ClientId.UniqueThread, &Thread)))
            {
                *Context.TebAddress = Thread->Tcb.Teb;
                ObDereferenceObject(Thread);
            }
        }

        if (Context.ImageInfo != NULL)
            *Context.ImageInfo = ImageInfo;

        *ProcessHandle = hProcess;
        *ThreadHandle = hThread;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
    {
        Status = PspReportCreateState(CreateInfo,
                                      WriteOutput,
                                      PsCreateSuccess,
                                      PreviousMode,
                                      &FileHandle,
                                      &SectionHandle,
                                      Process,
                                      UserParameters,
                                      Params->Flags,
                                      0);
    }

    if (NT_SUCCESS(Status))
        goto Cleanup;

Fail:
    if (hThread != NULL)
        ObCloseHandle(hThread, PreviousMode);
    ObCloseHandle(hProcess, PreviousMode);
    PsTerminateProcess(Process, Status);

Cleanup:
    if (Process != NULL)
        ObDereferenceObject(Process);
    if (Params != NULL)
        ExFreePoolWithTag(Params, 0);
    if (SectionObject != NULL)
        ObDereferenceObject(SectionObject);
    if (SectionHandle != NULL)
        ObCloseHandle(SectionHandle, KernelMode);
    if (FileHandle != NULL)
        ObCloseHandle(FileHandle, KernelMode);
    if (Jobs != NULL)
    {
        for (Index = 0; Index < Context.JobCount; Index++)
        {
            if (Jobs[Index] != NULL)
                ObDereferenceObject(Jobs[Index]);
        }
        ExFreePoolWithTag(Jobs, TAG_PS_CREATE);
    }
    if (DebugObject != NULL)
        ObDereferenceObject(DebugObject);
    if (Token != NULL)
        ObDereferenceObject(Token);
    if (Parent != NULL)
        ObDereferenceObject(Parent);
    if (Context.JobHandles != NULL)
        ExFreePoolWithTag(Context.JobHandles, 0);
    if (Context.InheritHandles != NULL)
        ExFreePoolWithTag(Context.InheritHandles, 0);
    if (Context.ImageName.Buffer != NULL)
        ExFreePoolWithTag(Context.ImageName.Buffer, 0);

    return Status;
}

/* EOF */
