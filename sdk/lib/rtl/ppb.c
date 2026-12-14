/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS system libraries
 * FILE:              lib/rtl/ppb.c
 * PURPOSE:           Process parameters functions
 * PROGRAMMER:        Ariadne ( ariadne@xs4all.nl)
 */

/* INCLUDES ****************************************************************/

#include <rtl.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS *****************************************************************/

/* Windows 11 fields that follow EnvironmentSize in the parameter block */
typedef struct _RTLP_PARAMETERS_TAIL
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
} RTLP_PARAMETERS_TAIL, *PRTLP_PARAMETERS_TAIL;

#define RTLP_PARAMETERS_TAIL_OFFSET \
    (FIELD_OFFSET(RTL_USER_PROCESS_PARAMETERS, EnvironmentSize) + sizeof(SIZE_T))

/* Header size of a Windows 11 parameter block, strings start right after it */
#ifdef _WIN64
#define RTLP_PARAMETERS_HEADER_SIZE     0x450
#else
#define RTLP_PARAMETERS_HEADER_SIZE     0x2C8
#endif

C_ASSERT(RTLP_PARAMETERS_TAIL_OFFSET + sizeof(RTLP_PARAMETERS_TAIL) <= RTLP_PARAMETERS_HEADER_SIZE);

#define RtlpParametersTail(Params) \
    ((PRTLP_PARAMETERS_TAIL)((PUCHAR)(Params) + RTLP_PARAMETERS_TAIL_OFFSET))

/* The current directory always gets room for MAX_PATH characters */
#define RTLP_CURDIR_CAPACITY            (MAX_PATH * sizeof(WCHAR))

#define RtlpParameterSpace(Bytes)       ALIGN_UP_BY((SIZE_T)(Bytes), sizeof(PVOID))

static UNICODE_STRING RtlpEmptyParameter = RTL_CONSTANT_STRING(L"");
static const WCHAR RtlpEmptyEnvironment[2] = { UNICODE_NULL, UNICODE_NULL };

/* FUNCTIONS ****************************************************************/

/**
 * @brief Checks a caller string: the length fits, and a buffer backs it.
 */
static
BOOLEAN
NTAPI
RtlpIsValidParameterString(
    _In_ PCUNICODE_STRING String)
{
    if (String->Length > String->MaximumLength)
        return FALSE;

    return (String->Length == 0) || (String->Buffer != NULL);
}

/**
 * @brief Returns the bytes of a double null terminated environment block.
 */
static
SIZE_T
NTAPI
RtlpEnvironmentBytes(
    _In_ PCWSTR Environment)
{
    PCWSTR Scan = Environment;

    do
    {
        Scan += wcslen(Scan) + 1;
    } while (*Scan != UNICODE_NULL);

    return (SIZE_T)((PUCHAR)(Scan + 1) - (PUCHAR)Environment);
}

/**
 * @brief Copies a string to the cursor with the given capacity, zero filling the rest.
 */
static
VOID
NTAPI
RtlpPlaceParameterString(
    _Inout_ PUCHAR *Cursor,
    _Out_ PUNICODE_STRING Destination,
    _In_ PCUNICODE_STRING Source,
    _In_ ULONG Capacity)
{
    PUCHAR Buffer = *Cursor;

    if (Source->Buffer && Source->Length)
        RtlMoveMemory(Buffer, Source->Buffer, Source->Length);

    Destination->Buffer = (PWSTR)Buffer;
    Destination->Length = Source->Length;
    Destination->MaximumLength = (USHORT)Capacity;

    if (Source->Length < (USHORT)Capacity)
        RtlZeroMemory(Buffer + Source->Length, (USHORT)Capacity - Source->Length);

    *Cursor = Buffer + RtlpParameterSpace(Capacity);
}

/**
 * @brief Tells whether a block carries the Windows 11 fields.
 *
 * @remarks Blocks laid out for the older header keep string data where
 *          RedirectionDllName lives, so it is only touched when no string
 *          starts inside the Windows 11 header.
 */
static
BOOLEAN
NTAPI
RtlpHasParametersTail(
    _In_ PRTL_USER_PROCESS_PARAMETERS Params)
{
    ULONG_PTR Base = (Params->Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED) ? (ULONG_PTR)Params : 0;
    PWSTR Buffers[8];
    ULONG Index;

    if (Params->Length < RTLP_PARAMETERS_HEADER_SIZE)
        return FALSE;

    Buffers[0] = Params->CurrentDirectory.DosPath.Buffer;
    Buffers[1] = Params->DllPath.Buffer;
    Buffers[2] = Params->ImagePathName.Buffer;
    Buffers[3] = Params->CommandLine.Buffer;
    Buffers[4] = Params->WindowTitle.Buffer;
    Buffers[5] = Params->DesktopInfo.Buffer;
    Buffers[6] = Params->ShellInfo.Buffer;
    Buffers[7] = Params->RuntimeData.Buffer;

    for (Index = 0; Index < RTL_NUMBER_OF(Buffers); Index++)
    {
        if (Buffers[Index] && ((ULONG_PTR)Buffers[Index] - Base) < RTLP_PARAMETERS_HEADER_SIZE)
            return FALSE;
    }

    return TRUE;
}

/**
 * @brief Moves every string buffer of a block between offsets and pointers.
 *
 * @param[in] Delta
 * Block address to add, or its negation to subtract.
 */
static
VOID
NTAPI
RtlpRebaseParameterStrings(
    _Inout_ PRTL_USER_PROCESS_PARAMETERS Params,
    _In_ BOOLEAN HasTail,
    _In_ LONG_PTR Delta)
{
    PUNICODE_STRING Strings[9];
    ULONG Count = 0;
    ULONG Index;

    Strings[Count++] = &Params->CurrentDirectory.DosPath;
    Strings[Count++] = &Params->DllPath;
    Strings[Count++] = &Params->ImagePathName;
    Strings[Count++] = &Params->CommandLine;
    Strings[Count++] = &Params->WindowTitle;
    Strings[Count++] = &Params->DesktopInfo;
    Strings[Count++] = &Params->ShellInfo;
    Strings[Count++] = &Params->RuntimeData;
    if (HasTail)
        Strings[Count++] = &RtlpParametersTail(Params)->RedirectionDllName;

    for (Index = 0; Index < Count; Index++)
    {
        if (Strings[Index]->Buffer)
            Strings[Index]->Buffer = (PWSTR)((LONG_PTR)Strings[Index]->Buffer + Delta);
    }
}

/**
 * @brief Builds a parameter block with every string and the environment in
 *        one heap allocation.
 */
static
NTSTATUS
NTAPI
RtlpBuildProcessParameters(
    _Out_ PRTL_USER_PROCESS_PARAMETERS *ProcessParameters,
    _In_ PUNICODE_STRING ImagePathName,
    _In_opt_ PUNICODE_STRING DllPath,
    _In_opt_ PUNICODE_STRING CurrentDirectory,
    _In_opt_ PUNICODE_STRING CommandLine,
    _In_opt_ PVOID Environment,
    _In_opt_ PUNICODE_STRING WindowTitle,
    _In_opt_ PUNICODE_STRING DesktopInfo,
    _In_opt_ PUNICODE_STRING ShellInfo,
    _In_opt_ PUNICODE_STRING RuntimeData,
    _In_opt_ PUNICODE_STRING RedirectionDllName,
    _In_ ULONG Flags)
{
    PRTL_USER_PROCESS_PARAMETERS Current = NULL;
    PRTL_USER_PROCESS_PARAMETERS Params;
    PUNICODE_STRING Title, Desktop, Shell, Runtime;
    SIZE_T BlockSize, EnvironmentSize, EnvironmentSpace;
    SIZE_T DirectoryChars = 0;
    BOOLEAN AppendBackslash = FALSE;
    PUCHAR Cursor;
    ULONG CommandLineCapacity;

    if (Flags & ~RTL_USER_PROCESS_PARAMETERS_NORMALIZED)
        return STATUS_INVALID_PARAMETER;

    if (RtlpGetMode() == UserMode)
        Current = NtCurrentPeb()->ProcessParameters;

    if (!ImagePathName || !RtlpIsValidParameterString(ImagePathName))
        return STATUS_INVALID_PARAMETER;
    if (DllPath && !RtlpIsValidParameterString(DllPath))
        return STATUS_INVALID_PARAMETER;

    /* A directory without a trailing backslash gets one, so it must leave room */
    if (CurrentDirectory)
    {
        DirectoryChars = CurrentDirectory->Length / sizeof(WCHAR);
        if (!RtlpIsValidParameterString(CurrentDirectory) || DirectoryChars == 0)
            return STATUS_INVALID_PARAMETER;

        if (CurrentDirectory->Buffer[DirectoryChars - 1] != L'\\')
        {
            if (DirectoryChars > MAX_PATH - 1)
                return STATUS_INVALID_PARAMETER;
            AppendBackslash = TRUE;
        }
        else if (DirectoryChars > MAX_PATH)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    if ((CommandLine && !RtlpIsValidParameterString(CommandLine)) ||
        (WindowTitle && !RtlpIsValidParameterString(WindowTitle)) ||
        (DesktopInfo && !RtlpIsValidParameterString(DesktopInfo)) ||
        (ShellInfo && !RtlpIsValidParameterString(ShellInfo)) ||
        (RuntimeData && !RtlpIsValidParameterString(RuntimeData)) ||
        (RedirectionDllName && !RtlpIsValidParameterString(RedirectionDllName)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Missing strings become empty ones, the command line falls back to the image */
    if (!CommandLine)
        CommandLine = ImagePathName;
    Title = WindowTitle ? WindowTitle : &RtlpEmptyParameter;
    Desktop = DesktopInfo ? DesktopInfo : &RtlpEmptyParameter;
    Shell = ShellInfo ? ShellInfo : &RtlpEmptyParameter;
    Runtime = RuntimeData ? RuntimeData : &RtlpEmptyParameter;

    BlockSize = RTLP_PARAMETERS_HEADER_SIZE + RTLP_CURDIR_CAPACITY +
                RtlpParameterSpace(ImagePathName->Length + sizeof(WCHAR)) +
                RtlpParameterSpace(CommandLine->Length + sizeof(WCHAR)) +
                RtlpParameterSpace(Title->MaximumLength) +
                RtlpParameterSpace(Desktop->MaximumLength) +
                RtlpParameterSpace(Shell->MaximumLength);
    if (Runtime->Length)
        BlockSize += RtlpParameterSpace(Runtime->MaximumLength);
    if (DllPath)
        BlockSize += RtlpParameterSpace(DllPath->MaximumLength);
    if (RedirectionDllName)
        BlockSize += RtlpParameterSpace(RedirectionDllName->MaximumLength);

    /* Kernel mode callers have no environment to inherit */
    if (!Environment && !Current)
        Environment = (PVOID)RtlpEmptyEnvironment;

    if (Environment)
        EnvironmentSize = RtlpEnvironmentBytes(Environment);
    else
        EnvironmentSize = Current->Environment ? RtlpEnvironmentBytes(Current->Environment) : 0;

    for (;;)
    {
        EnvironmentSpace = RtlpParameterSpace(EnvironmentSize);
        if (EnvironmentSpace < EnvironmentSize || BlockSize + EnvironmentSpace < BlockSize)
            return STATUS_INTEGER_OVERFLOW;

        Params = RtlAllocateHeap(RtlGetProcessHeap(), 0, BlockSize + EnvironmentSpace);
        if (!Params)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (Environment)
        {
            RtlCopyMemory((PUCHAR)Params + BlockSize, Environment, EnvironmentSize);
            break;
        }

        /* The environment may have grown since it was measured, retry if so */
        RtlAcquirePebLock();
        EnvironmentSize = Current->Environment ? RtlpEnvironmentBytes(Current->Environment) : 0;
        if (EnvironmentSize <= EnvironmentSpace)
        {
            RtlCopyMemory((PUCHAR)Params + BlockSize, Current->Environment, EnvironmentSize);
            RtlReleasePebLock();
            EnvironmentSpace = RtlpParameterSpace(EnvironmentSize);
            break;
        }
        RtlReleasePebLock();
        RtlFreeHeap(RtlGetProcessHeap(), 0, Params);
    }

    RtlZeroMemory((PUCHAR)Params + BlockSize + EnvironmentSize, EnvironmentSpace - EnvironmentSize);
    RtlZeroMemory(Params, RTLP_PARAMETERS_HEADER_SIZE);

    Params->MaximumLength = (ULONG)BlockSize;
    Params->Length = (ULONG)BlockSize;
    Params->Flags = RTL_USER_PROCESS_PARAMETERS_NORMALIZED;
    Params->Environment = (PWSTR)((PUCHAR)Params + BlockSize);
    Params->EnvironmentSize = EnvironmentSpace;

    /* Only the new process group bit of the console flags carries over */
    if (Current)
        Params->ConsoleFlags = Current->ConsoleFlags & 1;

    Cursor = (PUCHAR)Params + RTLP_PARAMETERS_HEADER_SIZE;

    if (CurrentDirectory)
    {
        RtlpPlaceParameterString(&Cursor,
                                 &Params->CurrentDirectory.DosPath,
                                 CurrentDirectory,
                                 RTLP_CURDIR_CAPACITY);
        if (AppendBackslash)
        {
            Params->CurrentDirectory.DosPath.Buffer[DirectoryChars] = L'\\';
            Params->CurrentDirectory.DosPath.Length += sizeof(WCHAR);
        }
    }
    else if (Current)
    {
        RtlAcquirePebLock();
        RtlpPlaceParameterString(&Cursor,
                                 &Params->CurrentDirectory.DosPath,
                                 &Current->CurrentDirectory.DosPath,
                                 RTLP_CURDIR_CAPACITY);
        RtlReleasePebLock();
    }
    else
    {
        RtlpPlaceParameterString(&Cursor,
                                 &Params->CurrentDirectory.DosPath,
                                 &RtlpEmptyParameter,
                                 RTLP_CURDIR_CAPACITY);
    }

    if (DllPath)
        RtlpPlaceParameterString(&Cursor, &Params->DllPath, DllPath, DllPath->MaximumLength);

    if (RedirectionDllName)
    {
        RtlpPlaceParameterString(&Cursor,
                                 &RtlpParametersTail(Params)->RedirectionDllName,
                                 RedirectionDllName,
                                 RedirectionDllName->MaximumLength);
    }

    RtlpPlaceParameterString(&Cursor,
                             &Params->ImagePathName,
                             ImagePathName,
                             ImagePathName->Length + sizeof(WCHAR));

    /* A command line filling its buffer keeps that size, without a terminator */
    if (CommandLine->Length == CommandLine->MaximumLength)
        CommandLineCapacity = CommandLine->MaximumLength;
    else
        CommandLineCapacity = CommandLine->Length + sizeof(WCHAR);
    RtlpPlaceParameterString(&Cursor, &Params->CommandLine, CommandLine, CommandLineCapacity);

    RtlpPlaceParameterString(&Cursor, &Params->WindowTitle, Title, Title->MaximumLength);
    RtlpPlaceParameterString(&Cursor, &Params->DesktopInfo, Desktop, Desktop->MaximumLength);
    RtlpPlaceParameterString(&Cursor, &Params->ShellInfo, Shell, Shell->MaximumLength);
    if (Runtime->Length)
        RtlpPlaceParameterString(&Cursor, &Params->RuntimeData, Runtime, Runtime->MaximumLength);

    ASSERT((SIZE_T)(Cursor - (PUCHAR)Params) <= BlockSize);

    if (!(Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED))
        RtlDeNormalizeProcessParams(Params);

    *ProcessParameters = Params;
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlCreateProcessParametersEx(
    _Out_ PRTL_USER_PROCESS_PARAMETERS *ProcessParameters,
    _In_ PUNICODE_STRING ImagePathName,
    _In_opt_ PUNICODE_STRING DllPath,
    _In_opt_ PUNICODE_STRING CurrentDirectory,
    _In_opt_ PUNICODE_STRING CommandLine,
    _In_opt_ PVOID Environment,
    _In_opt_ PUNICODE_STRING WindowTitle,
    _In_opt_ PUNICODE_STRING DesktopInfo,
    _In_opt_ PUNICODE_STRING ShellInfo,
    _In_opt_ PUNICODE_STRING RuntimeData,
    _In_ ULONG Flags)
{
    return RtlpBuildProcessParameters(ProcessParameters,
                                      ImagePathName,
                                      DllPath,
                                      CurrentDirectory,
                                      CommandLine,
                                      Environment,
                                      WindowTitle,
                                      DesktopInfo,
                                      ShellInfo,
                                      RuntimeData,
                                      NULL,
                                      Flags);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlCreateProcessParameters(
    _Out_ PRTL_USER_PROCESS_PARAMETERS *ProcessParameters,
    _In_ PUNICODE_STRING ImagePathName,
    _In_opt_ PUNICODE_STRING DllPath,
    _In_opt_ PUNICODE_STRING CurrentDirectory,
    _In_opt_ PUNICODE_STRING CommandLine,
    _In_opt_ PWSTR Environment,
    _In_opt_ PUNICODE_STRING WindowTitle,
    _In_opt_ PUNICODE_STRING DesktopInfo,
    _In_opt_ PUNICODE_STRING ShellInfo,
    _In_opt_ PUNICODE_STRING RuntimeData)
{
    /* Same block as the Ex form, handed back with offsets */
    return RtlpBuildProcessParameters(ProcessParameters,
                                      ImagePathName,
                                      DllPath,
                                      CurrentDirectory,
                                      CommandLine,
                                      Environment,
                                      WindowTitle,
                                      DesktopInfo,
                                      ShellInfo,
                                      RuntimeData,
                                      NULL,
                                      0);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlDestroyProcessParameters(IN PRTL_USER_PROCESS_PARAMETERS ProcessParameters)
{
   RtlFreeHeap(RtlGetProcessHeap(), 0, ProcessParameters);
   return STATUS_SUCCESS;
}

/*
 * denormalize process parameters (Pointer-->Offset)
 *
 * @implemented
 */
PRTL_USER_PROCESS_PARAMETERS
NTAPI
RtlDeNormalizeProcessParams(
    _In_opt_ PRTL_USER_PROCESS_PARAMETERS Params)
{
    if (Params && (Params->Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED))
    {
        RtlpRebaseParameterStrings(Params, RtlpHasParametersTail(Params), -(LONG_PTR)Params);
        Params->Flags &= ~RTL_USER_PROCESS_PARAMETERS_NORMALIZED;
    }

    return Params;
}

/*
 * normalize process parameters (Offset-->Pointer)
 *
 * @implemented
 */
PRTL_USER_PROCESS_PARAMETERS
NTAPI
RtlNormalizeProcessParams(
    _In_opt_ PRTL_USER_PROCESS_PARAMETERS Params)
{
    if (Params && !(Params->Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED))
    {
        RtlpRebaseParameterStrings(Params, RtlpHasParametersTail(Params), (LONG_PTR)Params);
        Params->Flags |= RTL_USER_PROCESS_PARAMETERS_NORMALIZED;
    }

    return Params;
}

/* EOF */
