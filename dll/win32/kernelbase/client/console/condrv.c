/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console client on top of the console driver (\Device\ConDrv)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <k32.h>
#include <winioctl.h>
#include <ndk/sefuncs.h>
#include <drivers/condrv/ntddcon.h>

#define NDEBUG
#include <debug.h>

/* DEFINITIONS ****************************************************************/

/* Most buffers one user defined request can carry, header and body included */
#define CONDRV_MAX_IO_BUFFERS       10

/* Access used for every object this file opens on the device */
#define CONDRV_OBJECT_ACCESS        (FILE_GENERIC_READ | FILE_GENERIC_WRITE)

/* Owned standard handle bits of CONDRV_CLIENT_STATE */
#define CONDRV_OWNS_INPUT           0x1
#define CONDRV_OWNS_OUTPUT          0x2
#define CONDRV_OWNS_ERROR           0x4
#define CONDRV_OWNS_ALL             (CONDRV_OWNS_INPUT | CONDRV_OWNS_OUTPUT | CONDRV_OWNS_ERROR)

/* RTL_USER_PROCESS_PARAMETERS::ConsoleFlags set by the parent */
#define CONDRV_FLAG_SANITIZE_STD    0x2
#define CONDRV_FLAG_DROP_STD        0x4

/* Allocation mode for a process started with DETACHED_PROCESS */
#define CONDRV_MODE_DETACHED        ((LONG)-1)

/* NtSetInformationProcess class that records the console host of a process */
#define CONDRV_PROCESS_CONSOLE_HOST ((PROCESSINFOCLASS)49)

/* KUSER_SHARED_DATA::SharedDataFlags and its DbgConsoleBrokerEnabled bit */
#define CONDRV_SHARED_DATA_FLAGS    (*(volatile ULONG *)((ULONG_PTR)USER_SHARED_DATA + 0x2F0))
#define CONDRV_BROKER_ENABLED       0x40

/* NtSetSystemInformation class whose request loads the console driver */
#define CONDRV_SYSTEM_CONSOLE_INFORMATION ((SYSTEM_INFORMATION_CLASS)132)

/* Resize request written to the signal pipe of a pseudoconsole */
#define CONDRV_PTY_SIGNAL_RESIZE    8

#define CONDRV_SWITCH_UNKNOWN       0
#define CONDRV_SWITCH_LEGACY        1
#define CONDRV_SWITCH_DRIVER        2

typedef struct _CONDRV_IO_REQUEST
{
    HANDLE Client;
    ULONG InputCount;
    ULONG OutputCount;
    CD_IO_BUFFER Buffers[CONDRV_MAX_IO_BUFFERS];
} CONDRV_IO_REQUEST;

C_ASSERT(FIELD_OFFSET(CONDRV_IO_REQUEST, Buffers) == FIELD_OFFSET(CD_USER_DEFINED_IO, Buffers));

/* What a process holds while it is connected to a console */
typedef struct _CONDRV_CLIENT_STATE
{
    ULONG OwnedStdHandles;
    HANDLE Connection;
    HANDLE Reference;
    HANDLE StdInput;
    HANDLE StdOutput;
    HANDLE StdError;
    BOOLEAN Connected;
} CONDRV_CLIENT_STATE, *PCONDRV_CLIENT_STATE;

/* What an HPCON points to */
typedef struct _CONDRV_PSEUDO_CONSOLE
{
    HANDLE Signal;
    HANDLE Reference;
    HANDLE HostProcess;
} CONDRV_PSEUDO_CONSOLE, *PCONDRV_PSEUDO_CONSOLE;

typedef struct _CONDRV_RESIZE_SIGNAL
{
    USHORT Signal;
    SHORT Width;
    SHORT Height;
} CONDRV_RESIZE_SIGNAL;

C_ASSERT(sizeof(CONDRV_RESIZE_SIGNAL) == 6);

NTSYSAPI
NTSTATUS
NTAPI
RtlQueryActivationContextApplicationSettings(
    _In_ DWORD Flags,
    _In_opt_ HANDLE ActivationContext,
    _In_ PCWSTR Namespace,
    _In_ PCWSTR Setting,
    _Out_writes_opt_(BufferLength) PWSTR Buffer,
    _In_ SIZE_T BufferLength,
    _Out_opt_ SIZE_T *WrittenLength);

extern RTL_CRITICAL_SECTION ConsoleLock;

/* GLOBALS ********************************************************************/

BOOLEAN ConDrvActive = FALSE;

static LONG ConDrvSwitch = CONDRV_SWITCH_UNKNOWN;
static CONDRV_CLIENT_STATE ConDrvState;
static BOOLEAN ConDrvConsoleImage;

/* Allocation options: ALLOC_CONSOLE_MODE or CONDRV_MODE_DETACHED, 0 while unset */
static LONG ConDrvAllocMode;
static BOOLEAN ConDrvUseShowWindow;
static USHORT ConDrvShowWindow;

static UNICODE_STRING ConDrvServerName = RTL_CONSTANT_STRING(L"\\Device\\ConDrv\\Server");
static UNICODE_STRING ConDrvConnectName = RTL_CONSTANT_STRING(L"\\Device\\ConDrv\\Connect");
static UNICODE_STRING ConDrvRelativeConnectName = RTL_CONSTANT_STRING(L"\\Connect");
static UNICODE_STRING ConDrvReferenceName = RTL_CONSTANT_STRING(L"\\Reference");
static UNICODE_STRING ConDrvInputName = RTL_CONSTANT_STRING(L"\\Input");
static UNICODE_STRING ConDrvOutputName = RTL_CONSTANT_STRING(L"\\Output");

/* TRANSPORT ******************************************************************/

/**
 * @brief Sends one console API request to the server behind a device handle.
 *
 * Input buffers are the message followed by ExtraInput, output buffers the
 * message body followed by ExtraOutput.
 */
static
NTSTATUS
ConDrvIssue(
    _In_ HANDLE Device,
    _In_opt_ HANDLE Object,
    _Inout_ PCONDRV_API_MSG Message,
    _In_ ULONG ApiNumber,
    _In_ ULONG BodySize,
    _In_ ULONG ExtraInputCount,
    _In_reads_opt_(ExtraInputCount) const CD_IO_BUFFER *ExtraInput,
    _In_ ULONG ExtraOutputCount,
    _In_reads_opt_(ExtraOutputCount) const CD_IO_BUFFER *ExtraOutput)
{
    CONDRV_IO_REQUEST Request;
    IO_STATUS_BLOCK IoStatus;
    ULONG Next;
    ULONG Index;

    if (ExtraInputCount + ExtraOutputCount + 2 > CONDRV_MAX_IO_BUFFERS)
        return STATUS_NOT_SUPPORTED;

    if ((LONG_PTR)Device <= 0)
        return STATUS_INVALID_HANDLE;

    Message->Header.ApiNumber = ApiNumber;
    Message->Header.ApiDescriptorSize = BodySize;

    Request.Client = Object;
    Request.InputCount = 1 + ExtraInputCount;
    Request.OutputCount = 1 + ExtraOutputCount;

    Request.Buffers[0].Buffer = Message;
    Request.Buffers[0].Size = sizeof(Message->Header) + BodySize;
    Next = 1;

    for (Index = 0; Index < ExtraInputCount; Index++)
        Request.Buffers[Next++] = ExtraInput[Index];

    Request.Buffers[Next].Buffer = &Message->u;
    Request.Buffers[Next].Size = BodySize;
    Next++;

    for (Index = 0; Index < ExtraOutputCount; Index++)
        Request.Buffers[Next++] = ExtraOutput[Index];

    return NtDeviceIoControlFile(Device,
                                 NULL,
                                 NULL,
                                 NULL,
                                 &IoStatus,
                                 IOCTL_CONDRV_ISSUE_USER_IO,
                                 &Request,
                                 FIELD_OFFSET(CONDRV_IO_REQUEST, Buffers) + Next * sizeof(CD_IO_BUFFER),
                                 NULL,
                                 0);
}

/**
 * @brief Sends a request through the connection of the process.
 *
 * @param[in] Object
 * Console handle the request is about, or NULL for the console itself.
 */
static
NTSTATUS
ConDrvCallBuffers(
    _In_opt_ HANDLE Object,
    _Inout_ PCONDRV_API_MSG Message,
    _In_ ULONG ApiNumber,
    _In_ ULONG BodySize,
    _In_ ULONG ExtraInputCount,
    _In_reads_opt_(ExtraInputCount) const CD_IO_BUFFER *ExtraInput,
    _In_ ULONG ExtraOutputCount,
    _In_reads_opt_(ExtraOutputCount) const CD_IO_BUFFER *ExtraOutput)
{
    return ConDrvIssue(NtCurrentPeb()->ProcessParameters->ConsoleHandle,
                       Object,
                       Message,
                       ApiNumber,
                       BodySize,
                       ExtraInputCount,
                       ExtraInput,
                       ExtraOutputCount,
                       ExtraOutput);
}

static
NTSTATUS
ConDrvCall(
    _In_opt_ HANDLE Object,
    _Inout_ PCONDRV_API_MSG Message,
    _In_ ULONG ApiNumber,
    _In_ ULONG BodySize)
{
    return ConDrvCallBuffers(Object, Message, ApiNumber, BodySize, 0, NULL, 0, NULL);
}

/* Prepares an empty request */
#define ConDrvInitMessage(Message) RtlZeroMemory((Message), sizeof(*(Message)))

static
BOOL
ConDrvResult(
    _In_ NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
        return TRUE;

    BaseSetLastNTError(Status);
    return FALSE;
}

/* SWITCH *********************************************************************/

/**
 * @brief Reads HKLM\SYSTEM\CurrentControlSet\Control\Console "UseConsoleDriver".
 *
 * 0 or a missing value keeps the CSR console server, 1 selects the console
 * driver with conhost. The value is read once per process.
 */
BOOLEAN
WINAPI
ConDrvIsSelected(VOID)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Console");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"UseConsoleDriver");
    OBJECT_ATTRIBUTES Attributes;
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        ULONG Spare;
    } Value;
    ULONG Length;
    HANDLE Key;
    LONG Choice = CONDRV_SWITCH_LEGACY;
    NTSTATUS Status;

    if (ConDrvSwitch != CONDRV_SWITCH_UNKNOWN)
        return (ConDrvSwitch == CONDRV_SWITCH_DRIVER);

    InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryValueKey(Key,
                                 &ValueName,
                                 KeyValuePartialInformation,
                                 &Value,
                                 sizeof(Value),
                                 &Length);
        if (NT_SUCCESS(Status) &&
            (Value.Info.Type == REG_DWORD) &&
            (Value.Info.DataLength == sizeof(ULONG)) &&
            (*(PULONG)Value.Info.Data != 0))
        {
            Choice = CONDRV_SWITCH_DRIVER;
        }

        NtClose(Key);
    }

    InterlockedCompareExchange(&ConDrvSwitch, Choice, CONDRV_SWITCH_UNKNOWN);
    return (ConDrvSwitch == CONDRV_SWITCH_DRIVER);
}

/* OBJECTS ********************************************************************/

/**
 * @brief Creates an object on the console driver.
 *
 * @param[in] Root
 * Handle Name is relative to, or NULL when Name is absolute.
 */
static
NTSTATUS
ConDrvCreateObject(
    _Out_ PHANDLE Handle,
    _In_opt_ HANDLE Root,
    _In_ PUNICODE_STRING Name,
    _In_ BOOLEAN Inherit,
    _In_ ULONG Options,
    _In_reads_bytes_opt_(EaLength) PVOID EaBuffer,
    _In_ ULONG EaLength)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;

    InitializeObjectAttributes(&Attributes,
                               Name,
                               OBJ_CASE_INSENSITIVE | (Inherit ? OBJ_INHERIT : 0),
                               Root,
                               NULL);

    *Handle = NULL;
    return NtCreateFile(Handle,
                        CONDRV_OBJECT_ACCESS,
                        &Attributes,
                        &IoStatus,
                        NULL,
                        0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_CREATE,
                        Options,
                        EaBuffer,
                        EaLength);
}

/**
 * @brief Tells whether a handle is an object of the console driver.
 */
static
BOOLEAN
ConDrvIsDriverHandle(
    _In_ HANDLE Handle)
{
    FILE_FS_DEVICE_INFORMATION Device;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Status = NtQueryVolumeInformationFile(Handle,
                                          &IoStatus,
                                          &Device,
                                          sizeof(Device),
                                          FileFsDeviceInformation);
    return (NT_SUCCESS(Status) && (Device.DeviceType == FILE_DEVICE_CONSOLE));
}

/**
 * @brief Forgets a standard handle that belongs to a console, closing it when it is a driver object.
 */
static
VOID
ConDrvDropStdHandle(
    _Inout_ PHANDLE Handle)
{
    if (*Handle == NULL)
        return;

    if (!IsConsoleHandle(*Handle))
    {
        if (!ConDrvIsDriverHandle(*Handle))
            return;

        NtClose(*Handle);
    }

    *Handle = NULL;
}

/* Copies a string into a CONSOLE_SERVER_MSG field and NUL terminates it */
static
VOID
ConDrvCopyServerString(
    _Out_ PUSHORT Length,
    _Out_writes_bytes_(BufferSize) PWCHAR Buffer,
    _In_ USHORT BufferSize,
    _In_ PCUNICODE_STRING Source)
{
    USHORT Bytes = min(Source->Length, BufferSize - sizeof(WCHAR));

    RtlCopyMemory(Buffer, Source->Buffer, Bytes);
    Buffer[Bytes / sizeof(WCHAR)] = UNICODE_NULL;
    *Length = Bytes;
}

/* Reads the decimal number that follows Key in the shell information string */
static
ULONG
ConDrvShellInfoNumber(
    _In_ PCWSTR ShellInfo,
    _In_ PCWSTR Key)
{
    UNICODE_STRING Digits;
    PCWSTR Start;
    PCWSTR End;
    ULONG Number = 0;

    Start = wcsstr(ShellInfo, Key);
    if (Start == NULL)
        return 0;

    Start += wcslen(Key);
    for (End = Start; (*End >= L'0') && (*End <= L'9'); End++);

    Digits.Buffer = (PWSTR)Start;
    Digits.Length = Digits.MaximumLength = (USHORT)((End - Start) * sizeof(WCHAR));
    RtlUnicodeStringToInteger(&Digits, 0, &Number);
    return Number;
}

/**
 * @brief Describes this process and its window wishes to the server it connects to.
 */
static
VOID
ConDrvFillServerMessage(
    _Out_ PCONSOLE_SERVER_MSG Message)
{
    PPEB Peb = NtCurrentPeb();
    PRTL_USER_PROCESS_PARAMETERS Parameters = Peb->ProcessParameters;
    PLDR_DATA_TABLE_ENTRY Image;
    UNICODE_STRING Title;

    RtlZeroMemory(Message, sizeof(*Message));

    Message->ConsoleApp = ConDrvConsoleImage;
    Message->StartupFlags = Parameters->WindowFlags;
    Message->ProcessGroupId = HandleToUlong(NtCurrentTeb()->ClientId.UniqueProcess);
    Message->WindowVisible = (ConDrvAllocMode != ALLOC_CONSOLE_MODE_NO_WINDOW);

    if (Parameters->ShellInfo.Buffer != NULL)
    {
        Message->IconId = ConDrvShellInfoNumber(Parameters->ShellInfo.Buffer, L"dde.");

        if (Parameters->WindowFlags & STARTF_USEHOTKEY)
            Message->HotKey = HandleToUlong(Parameters->StandardInput);
        else
            Message->HotKey = ConDrvShellInfoNumber(Parameters->ShellInfo.Buffer, L"hotkey.");
    }

    if (Parameters->WindowFlags & STARTF_USEFILLATTRIBUTE)
        Message->FillAttribute = (USHORT)Parameters->FillAttribute;

    if (ConDrvUseShowWindow)
    {
        Message->StartupFlags |= STARTF_USESHOWWINDOW;
        Message->ShowWindow = ConDrvShowWindow;
    }

    if (Parameters->WindowFlags & STARTF_USECOUNTCHARS)
    {
        Message->ScreenBufferSize.X = (SHORT)Parameters->CountCharsX;
        Message->ScreenBufferSize.Y = (SHORT)Parameters->CountCharsY;
    }

    if (Parameters->WindowFlags & STARTF_USESIZE)
    {
        Message->WindowSize.X = (SHORT)Parameters->CountX;
        Message->WindowSize.Y = (SHORT)Parameters->CountY;
    }

    if (Parameters->WindowFlags & STARTF_USEPOSITION)
    {
        Message->WindowOrigin.X = (SHORT)Parameters->StartingX;
        Message->WindowOrigin.Y = (SHORT)Parameters->StartingY;
    }

    if (Parameters->WindowTitle.Buffer != NULL)
        Title = Parameters->WindowTitle;
    else
        RtlInitUnicodeString(&Title, L"Command Prompt");

    ConDrvCopyServerString(&Message->TitleLength, Message->Title, sizeof(Message->Title), &Title);

    Image = CONTAINING_RECORD(Peb->Ldr->InLoadOrderModuleList.Flink, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
    ConDrvCopyServerString(&Message->ApplicationNameLength,
                           Message->ApplicationName,
                           sizeof(Message->ApplicationName),
                           &Image->BaseDllName);

    ConDrvCopyServerString(&Message->CurrentDirectoryLength,
                           Message->CurrentDirectory,
                           sizeof(Message->CurrentDirectory),
                           &Parameters->CurrentDirectory.DosPath);
}

/**
 * @brief Opens a connection, which makes the server accept this process as a client.
 *
 * @param[in] Root
 * Reference handle of the console, or NULL to go through \Device\ConDrv\Connect.
 *
 * @param[in] ExtraName
 * Optional second extended attribute, "attach" or "broker".
 */
static
NTSTATUS
ConDrvConnect(
    _Out_ PHANDLE Connection,
    _In_opt_ HANDLE Root,
    _In_opt_z_ PCSTR ExtraName,
    _In_reads_bytes_opt_(ExtraSize) const VOID *ExtraValue,
    _In_ USHORT ExtraSize)
{
    PFILE_FULL_EA_INFORMATION First;
    PFILE_FULL_EA_INFORMATION Second;
    UCHAR NameLength;
    ULONG FirstSize;
    ULONG TotalSize;
    NTSTATUS Status;

    *Connection = NULL;

    FirstSize = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) +
                sizeof(CD_SERVER_EA_NAME) +
                sizeof(CONSOLE_SERVER_MSG);
    TotalSize = FirstSize;

    if (ExtraName != NULL)
    {
        /* The second attribute starts on a ULONG boundary */
        NameLength = (UCHAR)strlen(ExtraName);
        FirstSize = ALIGN_UP_BY(FirstSize, sizeof(ULONG));
        TotalSize = FirstSize +
                    FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) +
                    NameLength + 1 +
                    ExtraSize;
    }

    First = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, TotalSize);
    if (First == NULL)
        return STATUS_NO_MEMORY;

    First->EaNameLength = sizeof(CD_SERVER_EA_NAME) - 1;
    First->EaValueLength = sizeof(CONSOLE_SERVER_MSG);
    RtlCopyMemory(First->EaName, CD_SERVER_EA_NAME, sizeof(CD_SERVER_EA_NAME));
    ConDrvFillServerMessage((PCONSOLE_SERVER_MSG)&First->EaName[sizeof(CD_SERVER_EA_NAME)]);

    if (ExtraName != NULL)
    {
        First->NextEntryOffset = FirstSize;
        Second = (PFILE_FULL_EA_INFORMATION)((PUCHAR)First + FirstSize);
        Second->EaNameLength = NameLength;
        Second->EaValueLength = ExtraSize;
        RtlCopyMemory(Second->EaName, ExtraName, NameLength + 1);
        RtlCopyMemory(&Second->EaName[NameLength + 1], ExtraValue, ExtraSize);
    }

    Status = ConDrvCreateObject(Connection,
                                Root,
                                Root ? &ConDrvRelativeConnectName : &ConDrvConnectName,
                                FALSE,
                                FILE_SYNCHRONOUS_IO_NONALERT,
                                First,
                                TotalSize);

    RtlFreeHeap(RtlGetProcessHeap(), 0, First);
    return Status;
}

/* Closes what a connection state owns */
static
VOID
ConDrvReleaseState(
    _In_ PCONDRV_CLIENT_STATE State)
{
    if (State->Connected)
    {
        NtClose(State->Connection);
        NtClose(State->Reference);
    }

    if ((State->OwnedStdHandles & CONDRV_OWNS_INPUT) && State->StdInput)
        NtClose(State->StdInput);

    if ((State->OwnedStdHandles & CONDRV_OWNS_OUTPUT) && State->StdOutput)
        NtClose(State->StdOutput);

    if ((State->OwnedStdHandles & CONDRV_OWNS_ERROR) && State->StdError)
        NtClose(State->StdError);
}

/* Duplicates an output handle for standard error */
static
NTSTATUS
ConDrvCloneOutput(
    _In_ HANDLE Output,
    _Out_ PHANDLE Clone)
{
    return NtDuplicateObject(NtCurrentProcess(),
                             Output,
                             NtCurrentProcess(),
                             Clone,
                             0,
                             0,
                             DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES);
}

/**
 * @brief Opens new input, output and error objects for all three standard handles.
 */
static
NTSTATUS
ConDrvCreateStdObjects(
    _Inout_ PCONDRV_CLIENT_STATE State)
{
    HANDLE Input = NULL;
    HANDLE Output = NULL;
    HANDLE Error = NULL;
    NTSTATUS Status;

    Status = ConDrvCreateObject(&Input, State->Connection, &ConDrvInputName, TRUE,
                                FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ConDrvCreateObject(&Output, State->Connection, &ConDrvOutputName, TRUE,
                                FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(Status))
        Status = ConDrvCloneOutput(Output, &Error);

    if (!NT_SUCCESS(Status))
    {
        if (Output != NULL)
            NtClose(Output);
        NtClose(Input);
        return Status;
    }

    State->StdInput = Input;
    State->StdOutput = Output;
    State->StdError = Error;
    State->OwnedStdHandles = CONDRV_OWNS_ALL;
    return STATUS_SUCCESS;
}

/* A standard handle needs a console object when it is missing or a CSR console handle */
#define ConDrvStdHandleMissing(Handle) (((Handle) == NULL) || IsConsoleHandle(Handle))

/**
 * @brief Opens console objects only for the standard handles the process does not have.
 */
static
NTSTATUS
ConDrvSanitizeStdObjects(
    _Inout_ PCONDRV_CLIENT_STATE State)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    HANDLE Input = NULL;
    HANDLE Output = NULL;
    HANDLE Error = NULL;
    ULONG Owned = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    if (ConDrvStdHandleMissing(Parameters->StandardInput))
    {
        Status = ConDrvCreateObject(&Input, State->Connection, &ConDrvInputName, TRUE,
                                    FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(Status))
            return Status;

        Owned |= CONDRV_OWNS_INPUT;
    }

    if (ConDrvStdHandleMissing(Parameters->StandardOutput))
    {
        Status = ConDrvCreateObject(&Output, State->Connection, &ConDrvOutputName, TRUE,
                                    FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(Status))
            goto Failed;

        Owned |= CONDRV_OWNS_OUTPUT;
    }

    if (ConDrvStdHandleMissing(Parameters->StandardError))
    {
        if (Output != NULL)
        {
            Status = ConDrvCloneOutput(Output, &Error);
        }
        else
        {
            Status = ConDrvCreateObject(&Error, State->Connection, &ConDrvOutputName, TRUE,
                                        FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        }

        if (!NT_SUCCESS(Status))
            goto Failed;

        Owned |= CONDRV_OWNS_ERROR;
    }

    if (Owned & CONDRV_OWNS_INPUT)
        State->StdInput = Input;
    if (Owned & CONDRV_OWNS_OUTPUT)
        State->StdOutput = Output;
    if (Owned & CONDRV_OWNS_ERROR)
        State->StdError = Error;
    State->OwnedStdHandles = Owned;
    return Status;

Failed:
    if (Input != NULL)
        NtClose(Input);
    if (Output != NULL)
        NtClose(Output);
    return Status;
}

/* Gives the connection the standard handles the process start up asked for */
static
NTSTATUS
ConDrvSetUpStdObjects(
    _Inout_ PCONDRV_CLIENT_STATE State)
{
    NTSTATUS Status;

    if (NtCurrentPeb()->ProcessParameters->WindowFlags & STARTF_USESTDHANDLES)
        Status = ConDrvSanitizeStdObjects(State);
    else
        Status = ConDrvCreateStdObjects(State);

    if (!NT_SUCCESS(Status))
        ConDrvReleaseState(State);

    return Status;
}

/**
 * @brief Makes a connection state the one of the process.
 *
 * Updates the PEB console and standard handles, records the console host
 * and resets control handling.
 */
static
VOID
ConDrvCommitState(
    _In_ PCONDRV_CLIENT_STATE State)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    IO_STATUS_BLOCK IoStatus;
    ULONG64 ServerPid = 0;
    ULONG_PTR HostInfo;

    /* The standard handle slots no longer carry a hot key or shell data */
    Parameters->WindowFlags &= ~(STARTF_USEHOTKEY | STARTF_SHELLPRIVATE);
    Parameters->ConsoleHandle = State->Connection;

    if (State->Connection != NULL)
    {
        NtDeviceIoControlFile(State->Connection,
                              NULL,
                              NULL,
                              NULL,
                              &IoStatus,
                              IOCTL_CONDRV_GET_SERVER_PID,
                              NULL,
                              0,
                              &ServerPid,
                              sizeof(ServerPid));
    }

    ConDrvState = *State;

    if ((State->OwnedStdHandles & CONDRV_OWNS_INPUT) && State->StdInput)
        Parameters->StandardInput = State->StdInput;
    if ((State->OwnedStdHandles & CONDRV_OWNS_OUTPUT) && State->StdOutput)
        Parameters->StandardOutput = State->StdOutput;
    if ((State->OwnedStdHandles & CONDRV_OWNS_ERROR) && State->StdError)
        Parameters->StandardError = State->StdError;

    HostInfo = (ULONG_PTR)ServerPid | 1;
    NtSetInformationProcess(NtCurrentProcess(),
                            CONDRV_PROCESS_CONSOLE_HOST,
                            &HostInfo,
                            sizeof(HostInfo));

    InitializeCtrlHandling();
    SetTEBLangID();
}

/**
 * @brief Opens \Device\ConDrv\Server, asking for the driver to be loaded when it is missing.
 */
static
NTSTATUS
ConDrvOpenServer(
    _Out_ PHANDLE Server)
{
    UNICODE_STRING Service =
        RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\condrv");
    ULONG LoadRequest = 1;
    BOOLEAN WasEnabled;
    NTSTATUS Status;

    Status = ConDrvCreateObject(Server, NULL, &ConDrvServerName, TRUE, 0, NULL, 0);
    if (NT_SUCCESS(Status))
        return Status;

    NtSetSystemInformation(CONDRV_SYSTEM_CONSOLE_INFORMATION, &LoadRequest, sizeof(LoadRequest));

    Status = ConDrvCreateObject(Server, NULL, &ConDrvServerName, TRUE, 0, NULL, 0);
    if (NT_SUCCESS(Status))
        return Status;

    if ((Status != STATUS_OBJECT_NAME_NOT_FOUND) && (Status != STATUS_OBJECT_PATH_NOT_FOUND))
        return Status;

    /* The kernel did not load it, try the service ourselves */
    if (NT_SUCCESS(RtlAdjustPrivilege(SE_LOAD_DRIVER_PRIVILEGE, TRUE, FALSE, &WasEnabled)))
    {
        NtLoadDriver(&Service);
        if (!WasEnabled)
            RtlAdjustPrivilege(SE_LOAD_DRIVER_PRIVILEGE, FALSE, FALSE, &WasEnabled);
    }

    return ConDrvCreateObject(Server, NULL, &ConDrvServerName, TRUE, 0, NULL, 0);
}

/**
 * @brief Asks the driver to start conhost.exe for a new server.
 */
static
NTSTATUS
ConDrvLaunchServer(
    _In_ HANDLE Server,
    _In_ PUNICODE_STRING ImagePath,
    _In_ PUNICODE_STRING CommandLine)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Status = RtlCreateProcessParameters(&Parameters,
                                        ImagePath,
                                        NULL,
                                        NULL,
                                        CommandLine,
                                        NULL,
                                        NULL,
                                        &NtCurrentPeb()->ProcessParameters->DesktopInfo,
                                        NULL,
                                        NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The server starts on its own console state, not on ours */
    Parameters->ConsoleHandle = NULL;
    Parameters->ConsoleFlags = 0;
    Parameters->CurrentDirectory.Handle = NULL;
    RtlNormalizeProcessParams(Parameters);

    Status = NtDeviceIoControlFile(Server,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatus,
                                   IOCTL_CONDRV_LAUNCH_SERVER,
                                   Parameters,
                                   Parameters->Length,
                                   NULL,
                                   0);

    RtlDestroyProcessParameters(Parameters);
    return Status;
}

/**
 * @brief Connects through \Device\ConDrv\Connect, either attaching to the console
 * of another process or asking the console broker for a new one.
 */
static
NTSTATUS
ConDrvAttachOrBroker(
    _Out_ PCONDRV_CLIENT_STATE State,
    _In_ LONG ProcessId)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    WCHAR Desktop[MAX_PATH];
    LONG64 Target;
    HANDLE Connection;
    HANDLE Reference;
    USHORT Bytes;
    NTSTATUS Status;

    if (ProcessId != 0)
    {
        /* Sign extension turns ATTACH_PARENT_PROCESS into (HANDLE)-1 */
        Target = ProcessId;
        Status = ConDrvConnect(&Connection, NULL, CD_ATTACH_EA_NAME, &Target, sizeof(Target));
    }
    else
    {
        RtlZeroMemory(Desktop, sizeof(Desktop));
        Bytes = min(Parameters->DesktopInfo.Length, sizeof(Desktop) - sizeof(WCHAR));
        RtlCopyMemory(Desktop, Parameters->DesktopInfo.Buffer, Bytes);
        Status = ConDrvConnect(&Connection, NULL, CD_BROKER_EA_NAME, Desktop, sizeof(Desktop));
    }

    if (!NT_SUCCESS(Status))
        return Status;

    Status = ConDrvCreateObject(&Reference, Connection, &ConDrvReferenceName, FALSE,
                                FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Connection);
        return Status;
    }

    RtlZeroMemory(State, sizeof(*State));
    State->Connection = Connection;
    State->Reference = Reference;
    State->Connected = TRUE;

    return ConDrvSetUpStdObjects(State);
}

/**
 * @brief Creates a console for the process: a new server, a conhost.exe for it and a connection.
 */
static
NTSTATUS
ConDrvAllocate(
    _Out_ PCONDRV_CLIENT_STATE State)
{
    WCHAR CommandBuffer[280];
    UNICODE_STRING CommandLine;
    UNICODE_STRING ImagePath;
    HANDLE Server;
    HANDLE Reference;
    HANDLE Connection;
    NTSTATUS Status;

    if (CONDRV_SHARED_DATA_FLAGS & CONDRV_BROKER_ENABLED)
    {
        Status = ConDrvAttachOrBroker(State, 0);
        if (Status != STATUS_SERVER_DISABLED)
            return Status;
    }

    Status = RtlStringCbPrintfW(CommandBuffer,
                                sizeof(CommandBuffer),
                                L"\\??\\%s\\system32\\conhost.exe 0xffffffff -ForceV1",
                                SharedUserData->NtSystemRoot);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&CommandLine, CommandBuffer);

    /* The image path is the command line without its arguments */
    ImagePath = CommandLine;
    ImagePath.Length -= sizeof(L" 0xffffffff -ForceV1") - sizeof(UNICODE_NULL);

    Status = ConDrvOpenServer(&Server);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ConDrvCreateObject(&Reference, Server, &ConDrvReferenceName, FALSE,
                                FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        NtClose(Server);
        return Status;
    }

    Status = ConDrvLaunchServer(Server, &ImagePath, &CommandLine);
    NtClose(Server);

    if (NT_SUCCESS(Status))
        Status = ConDrvConnect(&Connection, Reference, NULL, NULL, 0);

    if (!NT_SUCCESS(Status))
    {
        NtClose(Reference);
        return Status;
    }

    RtlZeroMemory(State, sizeof(*State));
    State->Connection = Connection;
    State->Reference = Reference;
    State->Connected = TRUE;

    return ConDrvSetUpStdObjects(State);
}

/* PROCESS START UP ***********************************************************/

static
BOOLEAN
ConDrvImageIsConsole(VOID)
{
    PIMAGE_NT_HEADERS Headers = RtlImageNtHeader(NtCurrentPeb()->ImageBaseAddress);

    return (Headers && (Headers->OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI));
}

/* Turns the special PEB console handle values and STARTUPINFO show state into allocation options */
static
VOID
ConDrvCaptureStartOptions(VOID)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    HANDLE Console = Parameters->ConsoleHandle;

    if (ConDrvAllocMode == 0)
    {
        if ((Console == NULL) || (Console == HANDLE_CREATE_NEW_CONSOLE))
            ConDrvAllocMode = ALLOC_CONSOLE_MODE_NEW_WINDOW;
        else if (Console == HANDLE_CREATE_NO_WINDOW)
            ConDrvAllocMode = ALLOC_CONSOLE_MODE_NO_WINDOW;
        else if (Console == HANDLE_DETACHED_PROCESS)
            ConDrvAllocMode = CONDRV_MODE_DETACHED;
    }

    if (!ConDrvUseShowWindow && (Parameters->WindowFlags & STARTF_USESHOWWINDOW))
    {
        ConDrvUseShowWindow = TRUE;
        ConDrvShowWindow = (USHORT)Parameters->ShowWindowFlags;
    }
}

/**
 * @brief Decides whether start up gets the process a console.
 *
 * Only console images get one, unless their manifest sets the
 * consoleAllocationPolicy to detached and no console was handed down.
 */
static
BOOLEAN
ConDrvWantsConsole(VOID)
{
    HANDLE Console = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    WCHAR Policy[15];
    NTSTATUS Status;

    if (!ConDrvConsoleImage)
        return FALSE;

    Status = RtlQueryActivationContextApplicationSettings(0,
                                                          NULL,
                                                          L"http://schemas.microsoft.com/SMI/2024/WindowsSettings",
                                                          L"consoleAllocationPolicy",
                                                          Policy,
                                                          _countof(Policy),
                                                          NULL);
    if (!NT_SUCCESS(Status) || ((Policy[0] != L'd') && (Policy[0] != L'D')))
        return TRUE;

    return ((Console != NULL) && (Console != HANDLE_CREATE_NEW_CONSOLE));
}

/* Tells whether the caller runs in an app container */
static
BOOLEAN
ConDrvInAppContainer(VOID)
{
    ULONG AppContainer = 0;
    ULONG Length;
    HANDLE Token;
    NTSTATUS Status;

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = NtQueryInformationToken(Token, TokenIsAppContainer, &AppContainer, sizeof(AppContainer), &Length);
    NtClose(Token);

    return (NT_SUCCESS(Status) && (AppContainer != 0));
}

/**
 * @brief Connects the process to its console while kernelbase starts up.
 *
 * @return FALSE when no console could be set up. The caller then uses the
 * CSR console server instead.
 */
BOOLEAN
WINAPI
ConDrvProcessAttach(VOID)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    CONDRV_CLIENT_STATE State;
    HANDLE Inherited;
    HANDLE Connection;
    NTSTATUS Status;

    ConDrvConsoleImage = ConDrvImageIsConsole();
    ConDrvCaptureStartOptions();
    InitializeCtrlHandling();
    InitExeName();

    RtlZeroMemory(&State, sizeof(State));

    if (!ConDrvWantsConsole())
    {
        if (!ConDrvConsoleImage)
            Parameters->ConsoleHandle = NULL;

        if (!(Parameters->WindowFlags & STARTF_USEHOTKEY))
            ConDrvDropStdHandle(&Parameters->StandardInput);
        if (!(Parameters->WindowFlags & STARTF_SHELLPRIVATE))
            ConDrvDropStdHandle(&Parameters->StandardOutput);
        ConDrvDropStdHandle(&Parameters->StandardError);

        RtlZeroMemory(&ConDrvState, sizeof(ConDrvState));
        ConDrvActive = TRUE;
        return TRUE;
    }

    if (Parameters->ConsoleFlags & CONDRV_FLAG_DROP_STD)
    {
        ConDrvDropStdHandle(&Parameters->StandardInput);
        ConDrvDropStdHandle(&Parameters->StandardOutput);
        ConDrvDropStdHandle(&Parameters->StandardError);
    }

    Inherited = Parameters->ConsoleHandle;
    if (Inherited == HANDLE_DETACHED_PROCESS)
    {
        ConDrvActive = TRUE;
        ConDrvCommitState(&State);
        return TRUE;
    }

    if ((Inherited != NULL) &&
        (Inherited != HANDLE_CREATE_NEW_CONSOLE) &&
        (Inherited != HANDLE_CREATE_NO_WINDOW))
    {
        /* The parent handed down a reference to its console */
        Status = ConDrvConnect(&Connection, Inherited, NULL, NULL, 0);
        if (NT_SUCCESS(Status))
        {
            State.Connection = Connection;
            State.Reference = Inherited;
            State.Connected = TRUE;

            if (Parameters->ConsoleFlags & CONDRV_FLAG_SANITIZE_STD)
            {
                Status = ConDrvSanitizeStdObjects(&State);
                if (!NT_SUCCESS(Status))
                {
                    /* The reference is gone with the state */
                    ConDrvReleaseState(&State);
                    Parameters->ConsoleHandle = NULL;
                    return FALSE;
                }
            }

            ConDrvActive = TRUE;
            ConDrvCommitState(&State);
            return TRUE;
        }

        if ((Status != STATUS_ACCESS_DENIED) || !ConDrvInAppContainer())
        {
            DPRINT1("Connecting to the inherited console failed: 0x%08lx\n", Status);
            return FALSE;
        }

        NtClose(Inherited);
        Parameters->ConsoleHandle = NULL;
    }

    Status = ConDrvAllocate(&State);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Creating a console through the console driver failed: 0x%08lx\n", Status);
        return FALSE;
    }

    ConDrvActive = TRUE;
    ConDrvCommitState(&State);
    return TRUE;
}

/**
 * @brief Prepares the PEB for the CSR console server after the driver path failed.
 *
 * A console handle inherited from a driver console means nothing to the
 * CSR server, so it is closed and a new console is created instead.
 */
VOID
WINAPI
ConDrvAbandonInheritedConsole(VOID)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    HANDLE Console = Parameters->ConsoleHandle;

    if ((Console == NULL) ||
        (Console == HANDLE_DETACHED_PROCESS) ||
        (Console == HANDLE_CREATE_NEW_CONSOLE) ||
        (Console == HANDLE_CREATE_NO_WINDOW))
    {
        return;
    }

    if (ConDrvIsDriverHandle(Console))
    {
        NtClose(Console);
        Parameters->ConsoleHandle = NULL;
    }
}

/**
 * @brief Hands the console of the caller, or a pseudoconsole, to a new process.
 *
 * The CSR path passes console handles by value. Driver references are real
 * handles, so the child gets its own duplicate.
 */
VOID
WINAPI
ConDrvPrepareChildConsole(
    _In_ HANDLE ProcessHandle,
    _In_ PPEB RemotePeb,
    _In_ BOOLEAN ConsoleImage,
    _In_opt_ HPCON PseudoConsole)
{
    PRTL_USER_PROCESS_PARAMETERS RemoteParameters;
    HANDLE Console;
    HANDLE Duplicate = NULL;
    ULONG Flags;
    NTSTATUS Status;

    if (!ConDrvActive)
        return;

    Status = NtReadVirtualMemory(ProcessHandle,
                                 &RemotePeb->ProcessParameters,
                                 &RemoteParameters,
                                 sizeof(RemoteParameters),
                                 NULL);
    if (!NT_SUCCESS(Status))
        return;

    Status = NtReadVirtualMemory(ProcessHandle,
                                 &RemoteParameters->ConsoleHandle,
                                 &Console,
                                 sizeof(Console),
                                 NULL);
    if (NT_SUCCESS(Status))
    {
        Status = NtReadVirtualMemory(ProcessHandle,
                                     &RemoteParameters->ConsoleFlags,
                                     &Flags,
                                     sizeof(Flags),
                                     NULL);
    }

    if (!NT_SUCCESS(Status))
        return;

    if ((Console == HANDLE_DETACHED_PROCESS) ||
        (Console == HANDLE_CREATE_NEW_CONSOLE) ||
        (Console == HANDLE_CREATE_NO_WINDOW))
    {
        return;
    }

    if (PseudoConsole != NULL)
    {
        Console = ((PCONDRV_PSEUDO_CONSOLE)PseudoConsole)->Reference;
        Flags |= CONDRV_FLAG_SANITIZE_STD | CONDRV_FLAG_DROP_STD;
    }
    else if (ConDrvState.Reference != NULL)
    {
        Console = ConDrvState.Reference;
    }

    if ((Console != NULL) && ConsoleImage && !IsConsoleHandle(Console))
    {
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   Console,
                                   ProcessHandle,
                                   &Duplicate,
                                   0,
                                   0,
                                   DUPLICATE_SAME_ACCESS);
        if (!NT_SUCCESS(Status))
            Duplicate = NULL;
    }

    NtWriteVirtualMemory(ProcessHandle,
                         &RemoteParameters->ConsoleHandle,
                         &Duplicate,
                         sizeof(Duplicate),
                         NULL);
    NtWriteVirtualMemory(ProcessHandle,
                         &RemoteParameters->ConsoleFlags,
                         &Flags,
                         sizeof(Flags),
                         NULL);
}

/* ALLOCATION *****************************************************************/

static
HRESULT
ConDrvAllocWithOptions(
    _In_opt_ PALLOC_CONSOLE_OPTIONS Options,
    _Out_ PALLOC_CONSOLE_RESULT Result)
{
    CONDRV_CLIENT_STATE State;
    HRESULT Hr = S_OK;
    NTSTATUS Status;

    *Result = ALLOC_CONSOLE_RESULT_NO_CONSOLE;

    RtlEnterCriticalSection(&ConsoleLock);

    if (ConDrvState.Connected)
    {
        *Result = ALLOC_CONSOLE_RESULT_EXISTING_CONSOLE;
    }
    else
    {
        if (Options != NULL)
        {
            if (Options->mode != ALLOC_CONSOLE_MODE_DEFAULT)
                ConDrvAllocMode = Options->mode;

            if (Options->useShowWindow)
            {
                ConDrvUseShowWindow = TRUE;
                ConDrvShowWindow = Options->showWindow;
            }
        }

        if (ConDrvAllocMode != CONDRV_MODE_DETACHED)
        {
            Status = ConDrvAllocate(&State);
            if (NT_SUCCESS(Status))
            {
                ConDrvCommitState(&State);
                *Result = ALLOC_CONSOLE_RESULT_NEW_CONSOLE;
            }
            else
            {
                Hr = HRESULT_FROM_NT(Status);
            }
        }
    }

    RtlLeaveCriticalSection(&ConsoleLock);
    return Hr;
}

/*
 * @implemented
 */
HRESULT
WINAPI
AllocConsoleWithOptions(
    _In_opt_ PALLOC_CONSOLE_OPTIONS Options,
    _Out_opt_ PALLOC_CONSOLE_RESULT Result)
{
    ALLOC_CONSOLE_RESULT Outcome = ALLOC_CONSOLE_RESULT_NO_CONSOLE;
    HRESULT Hr = S_OK;
    DWORD Error;

    if (ConDrvActive)
    {
        Hr = ConDrvAllocWithOptions(Options, &Outcome);
    }
    else if (AllocConsole())
    {
        Outcome = ALLOC_CONSOLE_RESULT_NEW_CONSOLE;
    }
    else
    {
        /* The CSR server refuses a second console with access denied */
        Error = GetLastError();
        if (Error == ERROR_ACCESS_DENIED)
            Outcome = ALLOC_CONSOLE_RESULT_EXISTING_CONSOLE;
        else
            Hr = HRESULT_FROM_WIN32(Error);
    }

    if (Result != NULL)
        *Result = Outcome;

    return Hr;
}

BOOL
WINAPI
ConDrvAllocConsole(VOID)
{
    ALLOC_CONSOLE_OPTIONS Options = { ALLOC_CONSOLE_MODE_NEW_WINDOW, FALSE, 0 };
    ALLOC_CONSOLE_RESULT Result;
    HRESULT Hr;

    Hr = ConDrvAllocWithOptions(&Options, &Result);
    if (FAILED(Hr))
    {
        RtlSetLastWin32ErrorAndNtStatusFromNtStatus((NTSTATUS)(Hr & ~FACILITY_NT_BIT));
        return FALSE;
    }

    if (Result == ALLOC_CONSOLE_RESULT_EXISTING_CONSOLE)
    {
        RtlSetLastWin32ErrorAndNtStatusFromNtStatus(STATUS_ACCESS_DENIED);
        return FALSE;
    }

    return TRUE;
}

BOOL
WINAPI
ConDrvAttachConsole(
    _In_ DWORD ProcessId)
{
    CONDRV_CLIENT_STATE State;
    NTSTATUS Status;

    RtlEnterCriticalSection(&ConsoleLock);

    if (ConDrvState.Connected)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else
    {
        Status = ConDrvAttachOrBroker(&State, (LONG)ProcessId);
        if (NT_SUCCESS(Status))
            ConDrvCommitState(&State);
    }

    RtlLeaveCriticalSection(&ConsoleLock);

    if (NT_SUCCESS(Status))
        return TRUE;

    RtlSetLastWin32ErrorAndNtStatusFromNtStatus(Status);
    return FALSE;
}

BOOL
WINAPI
ConDrvFreeConsole(VOID)
{
    CONDRV_CLIENT_STATE Empty;

    RtlEnterCriticalSection(&ConsoleLock);

    if (ConDrvState.Connected)
    {
        ConDrvReleaseState(&ConDrvState);
        RtlZeroMemory(&Empty, sizeof(Empty));
        ConDrvCommitState(&Empty);
    }

    RtlLeaveCriticalSection(&ConsoleLock);
    return TRUE;
}

/*
 * @implemented
 */
HANDLE
WINAPI
BaseGetConsoleReference(VOID)
{
    return ConDrvState.Reference;
}

/**
 * @brief Opens CONIN$ or CONOUT$ of the console the process is connected to.
 */
HANDLE
WINAPI
ConDrvOpenConsole(
    _In_ LPCWSTR Name,
    _In_ DWORD DesiredAccess,
    _In_ BOOL InheritHandle,
    _In_ DWORD ShareMode)
{
    UNICODE_STRING Input = RTL_CONSTANT_STRING(L"\\Device\\ConDrv\\CurrentIn");
    UNICODE_STRING Output = RTL_CONSTANT_STRING(L"\\Device\\ConDrv\\CurrentOut");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    PUNICODE_STRING Device;
    HANDLE Handle;
    NTSTATUS Status;

    if (Name && (_wcsicmp(Name, CONSOLE_INPUT_FILE_NAME) == 0))
    {
        Device = &Input;
    }
    else if (Name && (_wcsicmp(Name, CONSOLE_OUTPUT_FILE_NAME) == 0))
    {
        Device = &Output;
    }
    else
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    InitializeObjectAttributes(&Attributes,
                               Device,
                               OBJ_CASE_INSENSITIVE | (InheritHandle ? OBJ_INHERIT : 0),
                               NULL,
                               NULL);

    Status = NtCreateFile(&Handle,
                          DesiredAccess | SYNCHRONIZE | FILE_READ_ATTRIBUTES,
                          &Attributes,
                          &IoStatus,
                          NULL,
                          0,
                          ShareMode,
                          FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return INVALID_HANDLE_VALUE;
    }

    return Handle;
}

/* INPUT **********************************************************************/

BOOL
WINAPI
ConDrvReadConsole(
    _In_ HANDLE Input,
    _Out_writes_bytes_(Count * (Unicode ? sizeof(WCHAR) : sizeof(CHAR))) PVOID Buffer,
    _In_ DWORD Count,
    _Out_ LPDWORD Read,
    _In_opt_ PCONSOLE_READCONSOLE_CONTROL Control,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Inputs[2];
    CD_IO_BUFFER Output;
    WCHAR ExeName[40];
    ULONG CharSize = Unicode ? sizeof(WCHAR) : sizeof(CHAR);
    USHORT ExeBytes;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);

    ExeBytes = GetCurrentExeName(ExeName, sizeof(ExeName));

    /* Text the caller already has goes back in front of the line */
    if (Unicode && (Control != NULL) && (Control->nLength == sizeof(*Control)))
    {
        if (Control->nInitialChars > Count)
        {
            RtlSetLastWin32ErrorAndNtStatusFromNtStatus(STATUS_INVALID_PARAMETER);
            return FALSE;
        }

        Message.u.Read.InitialNumBytes = Control->nInitialChars * sizeof(WCHAR);
        Message.u.Read.CtrlWakeupMask = Control->dwCtrlWakeupMask;
    }
    else
    {
        Control = NULL;
    }

    Message.u.Read.Unicode = Unicode;
    Message.u.Read.ProcessControlZ = FALSE;
    Message.u.Read.ExeNameLength = ExeBytes;

    Inputs[0].Buffer = ExeName;
    Inputs[0].Size = ExeBytes;
    Inputs[1].Buffer = Buffer;
    Inputs[1].Size = Message.u.Read.InitialNumBytes;
    Output.Buffer = Buffer;
    Output.Size = Count * CharSize;

    Status = ConDrvIssue(Input,
                         NULL,
                         &Message,
                         CONDRV_API_READ,
                         sizeof(Message.u.Read),
                         _countof(Inputs),
                         Inputs,
                         1,
                         &Output);
    if (NT_SUCCESS(Status))
    {
        *Read = Message.u.Read.NumBytes / CharSize;
        if (Control != NULL)
            Control->dwControlKeyState = Message.u.Read.ControlKeyState;
    }

    if ((Status == STATUS_ALERTED) || (Status == STATUS_CANCELLED))
    {
        /* Ctrl+C ended the read; let the handler thread run first */
        NtYieldExecution();
        Status = STATUS_CANCELLED;
    }

    if (NT_SUCCESS(Status))
        return TRUE;

    RtlSetLastWin32ErrorAndNtStatusFromNtStatus(Status);
    return (Status == STATUS_CANCELLED);
}

BOOL
WINAPI
ConDrvGetConsoleInput(
    _In_ HANDLE Input,
    _Out_writes_(Length) PINPUT_RECORD Buffer,
    _In_ DWORD Length,
    _Out_ LPDWORD Read,
    _In_ WORD Flags,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Records;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.GetInput.Flags = Flags;
    Message.u.GetInput.Unicode = Unicode;

    Records.Buffer = Buffer;
    Records.Size = Length * sizeof(INPUT_RECORD);

    /* A read that may wait goes straight to the input object */
    if (Flags & CONSOLE_READ_NOWAIT)
    {
        Status = ConDrvCallBuffers(Input, &Message, CONDRV_API_GET_INPUT, sizeof(Message.u.GetInput),
                                   0, NULL, 1, &Records);
    }
    else
    {
        Status = ConDrvIssue(Input, NULL, &Message, CONDRV_API_GET_INPUT, sizeof(Message.u.GetInput),
                             0, NULL, 1, &Records);
    }

    if (!NT_SUCCESS(Status))
    {
        *Read = 0;
        BaseSetLastNTError(Status);
        return FALSE;
    }

    *Read = Message.u.GetInput.NumRecords;
    return TRUE;
}

BOOL
WINAPI
ConDrvWriteConsoleInput(
    _In_ HANDLE Input,
    _In_reads_(Length) CONST INPUT_RECORD *Buffer,
    _In_ DWORD Length,
    _Out_ LPDWORD Written,
    _In_ BOOLEAN Unicode,
    _In_ BOOLEAN Append)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Records;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.WriteInput.Unicode = Unicode;
    Message.u.WriteInput.Append = Append;

    Records.Buffer = (PVOID)Buffer;
    Records.Size = Length * sizeof(INPUT_RECORD);

    Status = ConDrvCallBuffers(Input, &Message, CONDRV_API_WRITE_INPUT, sizeof(Message.u.WriteInput),
                               1, &Records, 0, NULL);
    *Written = Message.u.WriteInput.NumRecords;
    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvGetNumberOfConsoleInputEvents(
    _In_ HANDLE Input,
    _Out_ LPDWORD Count)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(Input, &Message, CONDRV_API_GET_INPUT_COUNT, sizeof(Message.u.InputCount));
    if (NT_SUCCESS(Status))
        *Count = Message.u.InputCount.ReadyEvents;

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvFlushConsoleInputBuffer(
    _In_ HANDLE Input)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    return ConDrvResult(ConDrvCall(Input, &Message, CONDRV_API_FLUSH_INPUT, 0));
}

/* OUTPUT *********************************************************************/

BOOL
WINAPI
ConDrvWriteConsole(
    _In_ HANDLE Output,
    _In_reads_bytes_(Count * (Unicode ? sizeof(WCHAR) : sizeof(CHAR))) CONST VOID *Buffer,
    _In_ DWORD Count,
    _Out_opt_ LPDWORD Written,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Text;
    NTSTATUS Status;

    if (NtCurrentPeb()->ProcessParameters->ConsoleHandle == NULL)
    {
        RtlSetLastWin32ErrorAndNtStatusFromNtStatus(STATUS_INVALID_HANDLE);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.Write.Unicode = Unicode;

    Text.Buffer = (PVOID)Buffer;
    Text.Size = Unicode ? Count * sizeof(WCHAR) : Count;

    Status = ConDrvIssue(Output, NULL, &Message, CONDRV_API_WRITE, sizeof(Message.u.Write),
                         1, &Text, 0, NULL);
    if (!NT_SUCCESS(Status))
    {
        /* A handle that is not an output object reads as a bad handle */
        if (Status == STATUS_INVALID_PARAMETER)
            Status = STATUS_INVALID_HANDLE;

        RtlSetLastWin32ErrorAndNtStatusFromNtStatus(Status);
        return FALSE;
    }

    if (Written != NULL)
        *Written = Unicode ? Message.u.Write.NumBytes / sizeof(WCHAR) : Message.u.Write.NumBytes;

    return TRUE;
}

/* Copies a rectangle of cells, each row Width cells long, between two cell grids */
static
NTSTATUS
ConDrvCopyCells(
    _Out_writes_(TargetSize.X * TargetSize.Y) PCHAR_INFO Target,
    _In_ COORD TargetSize,
    _In_ COORD TargetOrigin,
    _In_reads_(SourceSize.X * SourceSize.Y) CONST CHAR_INFO *Source,
    _In_ COORD SourceSize,
    _In_ COORD SourceOrigin,
    _In_ SHORT Width,
    _In_ SHORT Height)
{
    SHORT Row;

    if ((Width <= 0) || (Height <= 0))
        return STATUS_SUCCESS;

    if ((TargetOrigin.X < 0) || (TargetOrigin.Y < 0) ||
        (SourceOrigin.X < 0) || (SourceOrigin.Y < 0) ||
        (TargetOrigin.X + Width > TargetSize.X) ||
        (TargetOrigin.Y + Height > TargetSize.Y) ||
        (SourceOrigin.X + Width > SourceSize.X) ||
        (SourceOrigin.Y + Height > SourceSize.Y))
    {
        return STATUS_INVALID_PARAMETER;
    }

    for (Row = 0; Row < Height; Row++)
    {
        RtlCopyMemory(&Target[(TargetOrigin.Y + Row) * TargetSize.X + TargetOrigin.X],
                      &Source[(SourceOrigin.Y + Row) * SourceSize.X + SourceOrigin.X],
                      Width * sizeof(CHAR_INFO));
    }

    return STATUS_SUCCESS;
}

/* Clips a requested region to the part of the caller buffer that lies past BufferCoord */
static
VOID
ConDrvClipRegion(
    _In_ CONST SMALL_RECT *Region,
    _In_ COORD BufferSize,
    _In_ COORD BufferCoord,
    _Out_ PSHORT Width,
    _Out_ PSHORT Height)
{
    *Width = min(Region->Right - Region->Left + 1, BufferSize.X - BufferCoord.X);
    *Height = min(Region->Bottom - Region->Top + 1, BufferSize.Y - BufferCoord.Y);
}

BOOL
WINAPI
ConDrvReadConsoleOutput(
    _In_ HANDLE Output,
    _Out_ PCHAR_INFO Buffer,
    _In_ COORD BufferSize,
    _In_ COORD BufferCoord,
    _Inout_ PSMALL_RECT Region,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Cells;
    CHAR_INFO Single;
    PCHAR_INFO Grid = &Single;
    SMALL_RECT Read;
    COORD GridSize;
    COORD From;
    COORD To;
    SHORT Width;
    SHORT Height;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    ConDrvClipRegion(Region, BufferSize, BufferCoord, &Width, &Height);

    Message.u.Output.Unicode = Unicode;
    Message.u.Output.CharRegion.Left = Region->Left;
    Message.u.Output.CharRegion.Top = Region->Top;
    Message.u.Output.CharRegion.Right = Region->Left + Width - 1;
    Message.u.Output.CharRegion.Bottom = Region->Top + Height - 1;

    /* The server fills a grid shaped like the clipped request */
    Cells.Size = 0;
    if ((Width > 0) && (Height > 0))
        Cells.Size = Width * Height * sizeof(CHAR_INFO);

    if (Cells.Size > sizeof(Single))
    {
        Grid = RtlAllocateHeap(RtlGetProcessHeap(), 0, Cells.Size);
        if (Grid == NULL)
        {
            BaseSetLastNTError(STATUS_NO_MEMORY);
            return FALSE;
        }
    }

    Cells.Buffer = Grid;
    Status = ConDrvCallBuffers(Output, &Message, CONDRV_API_READ_OUTPUT, sizeof(Message.u.Output),
                               0, NULL, 1, &Cells);
    if (NT_SUCCESS(Status))
    {
        Read = Message.u.Output.CharRegion;
        if ((Read.Left > Read.Right) || (Read.Top > Read.Bottom))
        {
            Status = STATUS_INVALID_DEVICE_REQUEST;
        }
        else
        {
            GridSize.X = Width;
            GridSize.Y = Height;
            From.X = Read.Left - Region->Left;
            From.Y = Read.Top - Region->Top;
            To.X = BufferCoord.X + From.X;
            To.Y = BufferCoord.Y + From.Y;
            Status = ConDrvCopyCells(Buffer,
                                     BufferSize,
                                     To,
                                     Grid,
                                     GridSize,
                                     From,
                                     Read.Right - Read.Left + 1,
                                     Read.Bottom - Read.Top + 1);
        }
    }

    if (Grid != &Single)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Grid);

    *Region = Message.u.Output.CharRegion;
    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvWriteConsoleOutput(
    _In_ HANDLE Output,
    _In_ CONST CHAR_INFO *Buffer,
    _In_ COORD BufferSize,
    _In_ COORD BufferCoord,
    _Inout_ PSMALL_RECT Region,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Cells;
    CHAR_INFO Single;
    PCHAR_INFO Grid = &Single;
    COORD GridSize;
    COORD Origin = { 0, 0 };
    SHORT Width;
    SHORT Height;
    NTSTATUS Status;

    ConDrvClipRegion(Region, BufferSize, BufferCoord, &Width, &Height);
    if ((Width <= 0) || (Height <= 0))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.Output.Unicode = Unicode;
    Message.u.Output.CharRegion.Left = Region->Left;
    Message.u.Output.CharRegion.Top = Region->Top;
    Message.u.Output.CharRegion.Right = Region->Left + Width - 1;
    Message.u.Output.CharRegion.Bottom = Region->Top + Height - 1;

    Cells.Size = Width * Height * sizeof(CHAR_INFO);
    if (Cells.Size > sizeof(Single))
    {
        Grid = RtlAllocateHeap(RtlGetProcessHeap(), 0, Cells.Size);
        if (Grid == NULL)
        {
            BaseSetLastNTError(STATUS_NO_MEMORY);
            return FALSE;
        }
    }

    /* The server takes the cells packed row after row */
    GridSize.X = Width;
    GridSize.Y = Height;
    Status = ConDrvCopyCells(Grid, GridSize, Origin, Buffer, BufferSize, BufferCoord, Width, Height);
    if (NT_SUCCESS(Status))
    {
        Cells.Buffer = Grid;
        Status = ConDrvCallBuffers(Output, &Message, CONDRV_API_WRITE_OUTPUT, sizeof(Message.u.Output),
                                   1, &Cells, 0, NULL);
    }

    if (Grid != &Single)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Grid);

    *Region = Message.u.Output.CharRegion;
    return ConDrvResult(Status);
}

/* Size of one element of a string request */
static
ULONG
ConDrvElementSize(
    _In_ ULONG ElementType)
{
    return (ElementType == CONDRV_ELEMENT_ASCII) ? sizeof(CHAR) : sizeof(WCHAR);
}

BOOL
WINAPI
ConDrvReadConsoleOutputString(
    _In_ HANDLE Output,
    _In_ ULONG ElementType,
    _Out_ PVOID Buffer,
    _In_ DWORD Length,
    _In_ COORD Coord,
    _Out_ LPDWORD Read)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Elements;
    ULONG64 Bytes = (ULONG64)Length * ConDrvElementSize(ElementType);
    NTSTATUS Status;

    if (Bytes > MAXULONG)
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.OutputString.Coord = Coord;
    Message.u.OutputString.StringType = ElementType;

    Elements.Buffer = Buffer;
    Elements.Size = (ULONG)Bytes;

    Status = ConDrvCallBuffers(Output, &Message, CONDRV_API_READ_OUTPUT_STRING, sizeof(Message.u.OutputString),
                               0, NULL, 1, &Elements);
    *Read = Message.u.OutputString.NumRecords;
    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvWriteConsoleOutputString(
    _In_ HANDLE Output,
    _In_ ULONG ElementType,
    _In_ CONST VOID *Buffer,
    _In_ DWORD Length,
    _In_ COORD Coord,
    _Out_ LPDWORD Written)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Elements;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.OutputString.Coord = Coord;
    Message.u.OutputString.StringType = ElementType;

    Elements.Buffer = (PVOID)Buffer;
    Elements.Size = Length * ConDrvElementSize(ElementType);

    Status = ConDrvCallBuffers(Output, &Message, CONDRV_API_WRITE_OUTPUT_STRING, sizeof(Message.u.OutputString),
                               1, &Elements, 0, NULL);
    *Written = Message.u.OutputString.NumRecords;
    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvFillConsoleOutput(
    _In_ HANDLE Output,
    _In_ ULONG ElementType,
    _In_ USHORT Element,
    _In_ DWORD Length,
    _In_ COORD Coord,
    _Out_ LPDWORD Written)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.Fill.WriteCoord = Coord;
    Message.u.Fill.ElementType = ElementType;
    Message.u.Fill.Element = Element;
    Message.u.Fill.Length = Length;

    Status = ConDrvCall(Output, &Message, CONDRV_API_FILL_OUTPUT, sizeof(Message.u.Fill));
    *Written = Message.u.Fill.Length;
    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvScrollConsoleScreenBuffer(
    _In_ HANDLE Output,
    _In_ CONST SMALL_RECT *ScrollRectangle,
    _In_opt_ CONST SMALL_RECT *ClipRectangle,
    _In_ COORD DestinationOrigin,
    _In_ CONST CHAR_INFO *Fill,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.Scroll.ScrollRectangle = *ScrollRectangle;
    if (ClipRectangle != NULL)
    {
        Message.u.Scroll.ClipRectangle = *ClipRectangle;
        Message.u.Scroll.Clip = TRUE;
    }
    Message.u.Scroll.Unicode = Unicode;
    Message.u.Scroll.DestinationOrigin = DestinationOrigin;
    Message.u.Scroll.Fill = *Fill;

    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SCROLL_BUFFER, sizeof(Message.u.Scroll)));
}

/* MODES AND SCREEN BUFFERS ***************************************************/

BOOL
WINAPI
ConDrvGetConsoleMode(
    _In_ HANDLE Handle,
    _Out_ LPDWORD Mode)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(Handle, &Message, CONDRV_API_GET_MODE, sizeof(Message.u.Mode));
    if (NT_SUCCESS(Status))
        *Mode = Message.u.Mode.Mode;

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvSetConsoleMode(
    _In_ HANDLE Handle,
    _In_ DWORD Mode)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.Mode.Mode = Mode;
    return ConDrvResult(ConDrvCall(Handle, &Message, CONDRV_API_SET_MODE, sizeof(Message.u.Mode)));
}

BOOL
WINAPI
ConDrvGetConsoleScreenBufferInfoEx(
    _In_ HANDLE Output,
    _Inout_ PCONSOLE_SCREEN_BUFFER_INFOEX Info)
{
    CONSOLE_SCREENBUFFERINFO_MSG *Reply;
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    if (Info->cbSize != sizeof(*Info))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(Output, &Message, CONDRV_API_GET_BUFFER_INFO, sizeof(Message.u.BufferInfo));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    Reply = &Message.u.BufferInfo;
    Info->dwSize = Reply->Size;
    Info->dwCursorPosition = Reply->CursorPosition;
    Info->wAttributes = Reply->Attributes;
    Info->srWindow.Left = Reply->ScrollPosition.X;
    Info->srWindow.Top = Reply->ScrollPosition.Y;
    Info->srWindow.Right = Reply->ScrollPosition.X + Reply->CurrentWindowSize.X - 1;
    Info->srWindow.Bottom = Reply->ScrollPosition.Y + Reply->CurrentWindowSize.Y - 1;
    Info->dwMaximumWindowSize = Reply->MaximumWindowSize;
    Info->wPopupAttributes = Reply->PopupAttributes;
    Info->bFullscreenSupported = Reply->FullscreenSupported;
    RtlCopyMemory(Info->ColorTable, Reply->ColorTable, sizeof(Info->ColorTable));
    return TRUE;
}

BOOL
WINAPI
ConDrvGetConsoleScreenBufferInfo(
    _In_ HANDLE Output,
    _Out_ PCONSOLE_SCREEN_BUFFER_INFO Info)
{
    CONSOLE_SCREEN_BUFFER_INFOEX Full;

    RtlZeroMemory(&Full, sizeof(Full));
    Full.cbSize = sizeof(Full);
    if (!ConDrvGetConsoleScreenBufferInfoEx(Output, &Full))
        return FALSE;

    Info->dwSize = Full.dwSize;
    Info->dwCursorPosition = Full.dwCursorPosition;
    Info->wAttributes = Full.wAttributes;
    Info->srWindow = Full.srWindow;
    Info->dwMaximumWindowSize = Full.dwMaximumWindowSize;
    return TRUE;
}

BOOL
WINAPI
ConDrvSetConsoleScreenBufferInfoEx(
    _In_ HANDLE Output,
    _In_ PCONSOLE_SCREEN_BUFFER_INFOEX Info)
{
    CONSOLE_SCREENBUFFERINFO_MSG *Request;
    CONDRV_API_MSG Message;

    if (Info->cbSize != sizeof(*Info))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Request = &Message.u.BufferInfo;
    Request->Size = Info->dwSize;
    Request->CursorPosition = Info->dwCursorPosition;
    Request->Attributes = Info->wAttributes;
    Request->PopupAttributes = Info->wPopupAttributes;

    /* The window travels as the distance between its edges */
    Request->CurrentWindowSize.X = Info->srWindow.Right - Info->srWindow.Left;
    Request->CurrentWindowSize.Y = Info->srWindow.Bottom - Info->srWindow.Top;
    Request->MaximumWindowSize = Info->dwMaximumWindowSize;
    RtlCopyMemory(Request->ColorTable, Info->ColorTable, sizeof(Request->ColorTable));

    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_BUFFER_INFO, sizeof(*Request)));
}

BOOL
WINAPI
ConDrvSetConsoleScreenBufferSize(
    _In_ HANDLE Output,
    _In_ COORD Size)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.Coord.Coord = Size;
    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_BUFFER_SIZE, sizeof(Message.u.Coord)));
}

BOOL
WINAPI
ConDrvSetConsoleCursorPosition(
    _In_ HANDLE Output,
    _In_ COORD Position)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.Coord.Coord = Position;
    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_CURSOR_POSITION, sizeof(Message.u.Coord)));
}

BOOL
WINAPI
ConDrvGetConsoleCursorInfo(
    _In_ HANDLE Output,
    _Out_ PCONSOLE_CURSOR_INFO Info)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(Output, &Message, CONDRV_API_GET_CURSOR_INFO, sizeof(Message.u.CursorInfo));
    if (NT_SUCCESS(Status))
    {
        Info->dwSize = Message.u.CursorInfo.CursorSize;
        Info->bVisible = Message.u.CursorInfo.Visible;
    }

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvSetConsoleCursorInfo(
    _In_ HANDLE Output,
    _In_ CONST CONSOLE_CURSOR_INFO *Info)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.CursorInfo.CursorSize = Info->dwSize;
    Message.u.CursorInfo.Visible = (BOOLEAN)Info->bVisible;
    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_CURSOR_INFO, sizeof(Message.u.CursorInfo)));
}

BOOL
WINAPI
ConDrvSetConsoleTextAttribute(
    _In_ HANDLE Output,
    _In_ WORD Attributes)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.TextAttribute.Attributes = Attributes;
    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_TEXT_ATTRIBUTE, sizeof(Message.u.TextAttribute)));
}

BOOL
WINAPI
ConDrvSetConsoleWindowInfo(
    _In_ HANDLE Output,
    _In_ BOOL Absolute,
    _In_ CONST SMALL_RECT *Window)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    Message.u.WindowInfo.Absolute = (BOOLEAN)Absolute;
    Message.u.WindowInfo.Window = *Window;
    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_WINDOW_INFO, sizeof(Message.u.WindowInfo)));
}

COORD
WINAPI
ConDrvGetLargestConsoleWindowSize(
    _In_ HANDLE Output)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(Output, &Message, CONDRV_API_GET_LARGEST_WINDOW, sizeof(Message.u.Coord));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        Message.u.Coord.Coord.X = 0;
        Message.u.Coord.Coord.Y = 0;
    }

    return Message.u.Coord.Coord;
}

BOOL
WINAPI
ConDrvSetConsoleActiveScreenBuffer(
    _In_ HANDLE Output)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    return ConDrvResult(ConDrvCall(Output, &Message, CONDRV_API_SET_ACTIVE_BUFFER, 0));
}

/**
 * @brief Creates a screen buffer object on the console of the process.
 *
 * A graphics buffer also gets its bitmap and mutex mapped into the process.
 */
HANDLE
WINAPI
ConDrvCreateConsoleScreenBuffer(
    _In_ DWORD DesiredAccess,
    _In_ DWORD ShareMode,
    _In_opt_ CONST SECURITY_ATTRIBUTES *SecurityAttributes,
    _In_ DWORD Flags,
    _Inout_opt_ PVOID ScreenBufferData)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\ConDrv\\ScreenBuffer");
    PCONSOLE_GRAPHICS_BUFFER_INFO Graphics = ScreenBufferData;
    CONSOLE_CREATESCREENBUFFER_MSG UNALIGNED *Create;
    PFILE_FULL_EA_INFORMATION Ea;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    CONDRV_API_MSG Message;
    ULONG InlineEa[6];
    ULONG BitmapLength = 0;
    ULONG EaLength;
    ULONG ObjectFlags = OBJ_CASE_INSENSITIVE;
    PVOID Descriptor = NULL;
    HANDLE Handle;
    NTSTATUS Status;

    /* One unnamed attribute carries the creation request, then the bitmap header */
    EaLength = ALIGN_UP_BY(FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + 1 + sizeof(*Create), sizeof(ULONG));
    Ea = (PFILE_FULL_EA_INFORMATION)InlineEa;

    if (Flags == CONSOLE_GRAPHICS_BUFFER)
    {
        BitmapLength = Graphics->dwBitMapInfoLength;
        if ((BitmapLength > MAXUSHORT) || ((USHORT)(BitmapLength + EaLength) < EaLength))
        {
            BaseSetLastNTError(STATUS_INTEGER_OVERFLOW);
            return INVALID_HANDLE_VALUE;
        }

        EaLength += BitmapLength;
        Ea = RtlAllocateHeap(RtlGetProcessHeap(), 0, EaLength);
        if (Ea == NULL)
        {
            BaseSetLastNTError(STATUS_NO_MEMORY);
            return INVALID_HANDLE_VALUE;
        }

        RtlCopyMemory((PUCHAR)Ea->EaName + 1 + sizeof(*Create), Graphics->lpBitMapInfo, BitmapLength);
    }

    Ea->NextEntryOffset = 0;
    Ea->Flags = 0;
    Ea->EaNameLength = 0;
    Ea->EaValueLength = (USHORT)(sizeof(*Create) + BitmapLength);
    Ea->EaName[0] = ANSI_NULL;

    Create = (PVOID)&Ea->EaName[1];
    Create->Flags = Flags;
    Create->BitmapInfoLength = BitmapLength;
    Create->Usage = (Flags == CONSOLE_GRAPHICS_BUFFER) ? Graphics->dwUsage : 0;

    if (SecurityAttributes != NULL)
    {
        if (SecurityAttributes->nLength != sizeof(*SecurityAttributes))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }

        Descriptor = SecurityAttributes->lpSecurityDescriptor;
        if (SecurityAttributes->bInheritHandle)
            ObjectFlags |= OBJ_INHERIT;
    }

    InitializeObjectAttributes(&Attributes, &Name, ObjectFlags, NULL, Descriptor);
    Status = NtCreateFile(&Handle,
                          DesiredAccess | SYNCHRONIZE,
                          &Attributes,
                          &IoStatus,
                          NULL,
                          0,
                          ShareMode,
                          FILE_CREATE,
                          FILE_SYNCHRONOUS_IO_NONALERT,
                          Ea,
                          EaLength);

Quit:
    if (Ea != (PFILE_FULL_EA_INFORMATION)InlineEa)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Ea);

    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return INVALID_HANDLE_VALUE;
    }

    if (Flags != CONSOLE_GRAPHICS_BUFFER)
        return Handle;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(Handle, &Message, CONDRV_API_MAP_BITMAP, sizeof(Message.u.MapBitmap));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        NtClose(Handle);
        return INVALID_HANDLE_VALUE;
    }

    Graphics->hMutex = Message.u.MapBitmap.Mutex;
    Graphics->lpBitMap = Message.u.MapBitmap.Bitmap;
    return Handle;
}

/* CONSOLE WIDE STATE *********************************************************/

DWORD
WINAPI
ConDrvGetConsoleTitle(
    _Out_writes_bytes_(BufferSize) PVOID Buffer,
    _In_ DWORD BufferSize,
    _In_ BOOLEAN Unicode,
    _In_ BOOLEAN Original)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Title;
    NTSTATUS Status;

    if (BufferSize == 0)
        return 0;

    ConDrvInitMessage(&Message);
    Message.u.GetTitle.Unicode = Unicode;
    Message.u.GetTitle.Original = Original;

    Title.Buffer = Buffer;
    Title.Size = BufferSize;

    Status = ConDrvCallBuffers(NULL, &Message, CONDRV_API_GET_TITLE, sizeof(Message.u.GetTitle),
                               0, NULL, 1, &Title);
    if (!NT_SUCCESS(Status))
    {
        RtlSetLastWin32ErrorAndNtStatusFromNtStatus(Status);
        return 0;
    }

    return Message.u.GetTitle.TitleLength;
}

BOOL
WINAPI
ConDrvSetConsoleTitle(
    _In_reads_bytes_(TitleSize) CONST VOID *Title,
    _In_ DWORD TitleSize,
    _In_ BOOLEAN Unicode)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Text;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.SetTitle.Unicode = Unicode;

    Text.Buffer = (PVOID)Title;
    Text.Size = TitleSize;

    Status = ConDrvCallBuffers(NULL, &Message, CONDRV_API_SET_TITLE, sizeof(Message.u.SetTitle),
                               1, &Text, 0, NULL);
    if (NT_SUCCESS(Status))
        return TRUE;

    RtlSetLastWin32ErrorAndNtStatusFromNtStatus(Status);
    return FALSE;
}

UINT
WINAPI
ConDrvGetConsoleCP(
    _In_ BOOLEAN Output)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.GetCP.Output = Output;
    Status = ConDrvCall(NULL, &Message, CONDRV_API_GET_CP, sizeof(Message.u.GetCP));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return 0;
    }

    return Message.u.GetCP.CodePage;
}

BOOL
WINAPI
ConDrvSetConsoleCP(
    _In_ UINT CodePage,
    _In_ BOOLEAN Output)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.SetCP.CodePage = CodePage;
    Message.u.SetCP.Output = Output;
    Status = ConDrvCall(NULL, &Message, CONDRV_API_SET_CP, sizeof(Message.u.SetCP));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    /* The output code page decides the language of the console threads */
    if (Output)
        SetTEBLangID();

    return TRUE;
}

HWND
WINAPI
ConDrvGetConsoleWindow(VOID)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(NULL, &Message, CONDRV_API_GET_CONSOLE_WINDOW, sizeof(Message.u.ConsoleWindow));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return NULL;
    }

    return Message.u.ConsoleWindow.hwnd;
}

DWORD
WINAPI
ConDrvGetConsoleProcessList(
    _Out_writes_(Count) LPDWORD List,
    _In_ DWORD Count)
{
    CONDRV_API_MSG Message;
    CD_IO_BUFFER Ids;
    NTSTATUS Status;

    if ((Count == 0) || (List == NULL))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return 0;
    }

    ConDrvInitMessage(&Message);
    Ids.Buffer = List;
    Ids.Size = Count * sizeof(DWORD);

    Status = ConDrvCallBuffers(NULL, &Message, CONDRV_API_GET_PROCESS_LIST, sizeof(Message.u.ProcessList),
                               0, NULL, 1, &Ids);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return 0;
    }

    return Message.u.ProcessList.dwProcessCount;
}

BOOL
WINAPI
ConDrvGenerateConsoleCtrlEvent(
    _In_ DWORD CtrlEvent,
    _In_ DWORD ProcessGroupId)
{
    CONDRV_API_MSG Message;

    if ((CtrlEvent != CTRL_C_EVENT) && (CtrlEvent != CTRL_BREAK_EVENT))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.CtrlEvent.CtrlEvent = CtrlEvent;
    Message.u.CtrlEvent.ProcessGroupId = ProcessGroupId;
    return ConDrvResult(ConDrvCall(NULL, &Message, CONDRV_API_CTRL_EVENT, sizeof(Message.u.CtrlEvent)));
}

BOOL
WINAPI
ConDrvGetConsoleDisplayMode(
    _Out_ LPDWORD ModeFlags)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(NULL, &Message, CONDRV_API_GET_DISPLAY_MODE, sizeof(Message.u.GetDisplayMode));
    if (NT_SUCCESS(Status))
        *ModeFlags = Message.u.GetDisplayMode.ModeFlags;

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvSetConsoleDisplayMode(
    _In_ HANDLE Output,
    _In_ DWORD Flags,
    _Out_opt_ PCOORD NewDimensions)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.SetDisplayMode.dwFlags = Flags;
    Status = ConDrvCall(Output, &Message, CONDRV_API_SET_DISPLAY_MODE, sizeof(Message.u.SetDisplayMode));
    if (NT_SUCCESS(Status) && (NewDimensions != NULL))
        *NewDimensions = Message.u.SetDisplayMode.ScreenBufferDimensions;

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvGetNumberOfConsoleMouseButtons(
    _Out_ LPDWORD Buttons)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(NULL, &Message, CONDRV_API_GET_MOUSE_INFO, sizeof(Message.u.MouseInfo));
    if (NT_SUCCESS(Status))
        *Buttons = Message.u.MouseInfo.NumButtons;

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvGetConsoleSelectionInfo(
    _Out_ PCONSOLE_SELECTION_INFO Info)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(NULL, &Message, CONDRV_API_GET_SELECTION_INFO, sizeof(Message.u.SelectionInfo));
    if (NT_SUCCESS(Status))
        *Info = Message.u.SelectionInfo.SelectionInfo;

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvGetConsoleHistoryInfo(
    _Inout_ PCONSOLE_HISTORY_INFO Info)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    if (Info->cbSize != sizeof(*Info))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Status = ConDrvCall(NULL, &Message, CONDRV_API_GET_HISTORY, sizeof(Message.u.History));
    if (NT_SUCCESS(Status))
    {
        Info->HistoryBufferSize = Message.u.History.HistoryBufferSize;
        Info->NumberOfHistoryBuffers = Message.u.History.NumberOfHistoryBuffers;
        Info->dwFlags = Message.u.History.dwFlags;
    }

    return ConDrvResult(Status);
}

BOOL
WINAPI
ConDrvSetConsoleHistoryInfo(
    _In_ PCONSOLE_HISTORY_INFO Info)
{
    CONDRV_API_MSG Message;

    if (Info->cbSize != sizeof(*Info))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.History.HistoryBufferSize = Info->HistoryBufferSize;
    Message.u.History.NumberOfHistoryBuffers = Info->NumberOfHistoryBuffers;
    Message.u.History.dwFlags = Info->dwFlags;
    return ConDrvResult(ConDrvCall(NULL, &Message, CONDRV_API_SET_HISTORY, sizeof(Message.u.History)));
}

COORD
WINAPI
ConDrvGetConsoleFontSize(
    _In_ HANDLE Output,
    _In_ DWORD FontIndex)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    ConDrvInitMessage(&Message);
    Message.u.FontSize.FontIndex = FontIndex;
    Status = ConDrvCall(Output, &Message, CONDRV_API_GET_FONT_SIZE, sizeof(Message.u.FontSize));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        Message.u.FontSize.FontSize.X = 0;
        Message.u.FontSize.FontSize.Y = 0;
    }

    return Message.u.FontSize.FontSize;
}

BOOL
WINAPI
ConDrvGetCurrentConsoleFontEx(
    _In_ HANDLE Output,
    _In_ BOOL MaximumWindow,
    _Inout_ PCONSOLE_FONT_INFOEX Info)
{
    CONDRV_API_MSG Message;
    NTSTATUS Status;

    if (Info->cbSize != sizeof(*Info))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.CurrentFont.MaximumWindow = (BOOLEAN)MaximumWindow;
    Status = ConDrvCall(Output, &Message, CONDRV_API_GET_CURRENT_FONT, sizeof(Message.u.CurrentFont));
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    Info->nFont = Message.u.CurrentFont.FontIndex;
    Info->dwFontSize = Message.u.CurrentFont.FontSize;
    Info->FontFamily = Message.u.CurrentFont.FontFamily;
    Info->FontWeight = Message.u.CurrentFont.FontWeight;
    RtlStringCchCopyW(Info->FaceName, _countof(Info->FaceName), Message.u.CurrentFont.FaceName);
    return TRUE;
}

BOOL
WINAPI
ConDrvGetCurrentConsoleFont(
    _In_ HANDLE Output,
    _In_ BOOL MaximumWindow,
    _Out_ PCONSOLE_FONT_INFO Info)
{
    CONSOLE_FONT_INFOEX Full;

    RtlZeroMemory(&Full, sizeof(Full));
    Full.cbSize = sizeof(Full);
    if (!ConDrvGetCurrentConsoleFontEx(Output, MaximumWindow, &Full))
        return FALSE;

    Info->nFont = Full.nFont;
    Info->dwFontSize = Full.dwFontSize;
    return TRUE;
}

/*
 * @implemented
 */
BOOL
WINAPI
SetCurrentConsoleFontEx(
    _In_ HANDLE hConsoleOutput,
    _In_ BOOL bMaximumWindow,
    _In_ PCONSOLE_FONT_INFOEX lpConsoleCurrentFontEx)
{
    CONDRV_API_MSG Message;

    if (!ConDrvActive)
    {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    if (lpConsoleCurrentFontEx->cbSize != sizeof(*lpConsoleCurrentFontEx))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    ConDrvInitMessage(&Message);
    Message.u.CurrentFont.MaximumWindow = (BOOLEAN)bMaximumWindow;
    Message.u.CurrentFont.FontIndex = lpConsoleCurrentFontEx->nFont;
    Message.u.CurrentFont.FontSize = lpConsoleCurrentFontEx->dwFontSize;
    Message.u.CurrentFont.FontFamily = lpConsoleCurrentFontEx->FontFamily;
    Message.u.CurrentFont.FontWeight = lpConsoleCurrentFontEx->FontWeight;
    RtlStringCchCopyW(Message.u.CurrentFont.FaceName,
                      _countof(Message.u.CurrentFont.FaceName),
                      lpConsoleCurrentFontEx->FaceName);

    return ConDrvResult(ConDrvCall(hConsoleOutput,
                                   &Message,
                                   CONDRV_API_SET_CURRENT_FONT,
                                   sizeof(Message.u.CurrentFont)));
}

/* Gives the calling thread the language the console picked for its output code page */
VOID
WINAPI
ConDrvSetThreadLangId(VOID)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    if (NT_SUCCESS(ConDrvCall(NULL, &Message, CONDRV_API_GET_LANGID, sizeof(Message.u.LangId))))
        SetThreadLocale(MAKELCID(Message.u.LangId.LangId, SORT_DEFAULT));
}

DWORD
WINAPI
ConDrvNotifyLastClose(VOID)
{
    CONDRV_API_MSG Message;

    ConDrvInitMessage(&Message);
    return ConDrvCall(NULL, &Message, CONDRV_API_NOTIFY_LAST_CLOSE, 0);
}

/* PSEUDOCONSOLES *************************************************************/

/* Turns the last Win32 error into an HRESULT */
static
HRESULT
ConDrvLastErrorResult(VOID)
{
    DWORD Error = GetLastError();

    return (Error != ERROR_SUCCESS) ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

/* Closes a handle unless it is NULL or INVALID_HANDLE_VALUE */
static
VOID
ConDrvCloseValid(
    _In_opt_ HANDLE Handle)
{
    if ((Handle != NULL) && (Handle != INVALID_HANDLE_VALUE))
        CloseHandle(Handle);
}

/**
 * @brief Creates a server, starts a headless conhost.exe on it and fills the pseudoconsole.
 */
static
HRESULT
ConDrvStartPseudoConsole(
    _In_opt_ HANDLE Token,
    _In_ COORD Size,
    _In_ HANDLE Input,
    _In_ HANDLE Output,
    _In_ DWORD Flags,
    _Inout_ PCONDRV_PSEUDO_CONSOLE Console)
{
    UNICODE_STRING ServerName = RTL_CONSTANT_STRING(L"\\Device\\ConDrv\\Server");
    LPPROC_THREAD_ATTRIBUTE_LIST AttributeList = NULL;
    OBJECT_ATTRIBUTES Attributes;
    SECURITY_ATTRIBUTES PipeAttributes;
    IO_STATUS_BLOCK IoStatus;
    PROCESS_INFORMATION Process;
    STARTUPINFOEXW Startup;
    WCHAR CommandLine[MAX_PATH];
    HANDLE Inherited[4];
    HANDLE Server = NULL;
    HANDLE Reference = NULL;
    HANDLE SignalRead = NULL;
    HANDLE SignalWrite = NULL;
    SIZE_T ListSize = 0;
    HRESULT Hr;
    NTSTATUS Status;

    if ((Size.X == 0) || (Size.Y == 0))
        return E_INVALIDARG;

    InitializeObjectAttributes(&Attributes, &ServerName, OBJ_CASE_INSENSITIVE | OBJ_INHERIT, NULL, NULL);
    Status = NtOpenFile(&Server,
                        GENERIC_ALL,
                        &Attributes,
                        &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        0);
    if (!NT_SUCCESS(Status))
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));

    InitializeObjectAttributes(&Attributes, &ConDrvReferenceName, OBJ_CASE_INSENSITIVE, Server, NULL);
    Status = NtOpenFile(&Reference,
                        GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                        &Attributes,
                        &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        Hr = HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
        goto Quit;
    }

    /* conhost reads resize requests from the other end of the signal pipe */
    PipeAttributes.nLength = sizeof(PipeAttributes);
    PipeAttributes.lpSecurityDescriptor = NULL;
    PipeAttributes.bInheritHandle = FALSE;
    if (!CreatePipe(&SignalRead, &SignalWrite, &PipeAttributes, 0) ||
        !SetHandleInformation(SignalRead, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
    {
        Hr = ConDrvLastErrorResult();
        goto Quit;
    }

    Status = RtlStringCchPrintfW(CommandLine,
                                 _countof(CommandLine),
                                 L"\\\\?\\%s\\system32\\conhost.exe --headless %s--width %hu --height %hu --signal 0x%x --server 0x%x",
                                 SharedUserData->NtSystemRoot,
                                 (Flags & PSEUDOCONSOLE_INHERIT_CURSOR) ? L"--inheritcursor " : L"",
                                 Size.X,
                                 Size.Y,
                                 HandleToUlong(SignalRead),
                                 HandleToUlong(Server));
    if (!NT_SUCCESS(Status))
    {
        Hr = HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
        goto Quit;
    }

    RtlZeroMemory(&Startup, sizeof(Startup));
    Startup.StartupInfo.cb = sizeof(Startup);
    Startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    Startup.StartupInfo.hStdInput = Input;
    Startup.StartupInfo.hStdOutput = Output;
    Startup.StartupInfo.hStdError = Output;

    /* Only these handles are meant for conhost */
    Inherited[0] = Server;
    Inherited[1] = Input;
    Inherited[2] = Output;
    Inherited[3] = SignalRead;

    InitializeProcThreadAttributeList(NULL, 1, 0, &ListSize);
    AttributeList = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ListSize);
    if (AttributeList == NULL)
    {
        Hr = E_OUTOFMEMORY;
        goto Quit;
    }

    if (!InitializeProcThreadAttributeList(AttributeList, 1, 0, &ListSize) ||
        !UpdateProcThreadAttribute(AttributeList,
                                   0,
                                   PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   Inherited,
                                   sizeof(Inherited),
                                   NULL,
                                   NULL))
    {
        Hr = ConDrvLastErrorResult();
        goto Quit;
    }

    Startup.lpAttributeList = AttributeList;
    if (!CreateProcessInternalW(Token,
                                NULL,
                                CommandLine,
                                NULL,
                                NULL,
                                TRUE,
                                EXTENDED_STARTUPINFO_PRESENT,
                                NULL,
                                NULL,
                                &Startup.StartupInfo,
                                &Process,
                                NULL))
    {
        Hr = ConDrvLastErrorResult();
        goto Quit;
    }

    CloseHandle(Process.hThread);

    Console->Signal = SignalWrite;
    Console->Reference = Reference;
    Console->HostProcess = Process.hProcess;
    SignalWrite = NULL;
    Reference = NULL;
    Hr = S_OK;

Quit:
    if (AttributeList != NULL)
    {
        DeleteProcThreadAttributeList(AttributeList);
        RtlFreeHeap(RtlGetProcessHeap(), 0, AttributeList);
    }

    if (SignalWrite != NULL)
        CloseHandle(SignalWrite);
    if (SignalRead != NULL)
        CloseHandle(SignalRead);
    if (Reference != NULL)
        NtClose(Reference);
    NtClose(Server);
    return Hr;
}

/*
 * @implemented
 */
HRESULT
WINAPI
CreatePseudoConsoleAsUser(
    _In_opt_ HANDLE hToken,
    _In_ COORD size,
    _In_ HANDLE hInput,
    _In_ HANDLE hOutput,
    _In_ DWORD dwFlags,
    _Out_ HPCON *phPC)
{
    PCONDRV_PSEUDO_CONSOLE Console;
    HANDLE Input = NULL;
    HANDLE Output = NULL;
    HRESULT Hr;

    if (phPC == NULL)
        return E_INVALIDARG;

    *phPC = NULL;

    if (((hInput == NULL) || (hInput == INVALID_HANDLE_VALUE)) &&
        ((hOutput == NULL) || (hOutput == INVALID_HANDLE_VALUE)))
    {
        return E_INVALIDARG;
    }

    /* A pseudoconsole needs the console driver and a conhost.exe that serves it */
    if (!ConDrvIsSelected())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    Console = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Console));
    if (Console == NULL)
        return E_OUTOFMEMORY;

    /* conhost gets inheritable copies of the caller pipes */
    if (!DuplicateHandle(GetCurrentProcess(), hInput, GetCurrentProcess(), &Input,
                         0, TRUE, DUPLICATE_SAME_ACCESS) ||
        !DuplicateHandle(GetCurrentProcess(), hOutput, GetCurrentProcess(), &Output,
                         0, TRUE, DUPLICATE_SAME_ACCESS))
    {
        Hr = ConDrvLastErrorResult();
        ConDrvCloseValid(Input);
        ClosePseudoConsole(Console);
        return Hr;
    }

    if (hToken == INVALID_HANDLE_VALUE)
        hToken = NULL;

    Hr = ConDrvStartPseudoConsole(hToken, size, Input, Output, dwFlags, Console);

    ConDrvCloseValid(Input);
    ConDrvCloseValid(Output);

    if (FAILED(Hr))
    {
        ClosePseudoConsole(Console);
        return Hr;
    }

    *phPC = Console;
    return S_OK;
}

/*
 * @implemented
 */
HRESULT
WINAPI
CreatePseudoConsole(
    _In_ COORD size,
    _In_ HANDLE hInput,
    _In_ HANDLE hOutput,
    _In_ DWORD dwFlags,
    _Out_ HPCON *phPC)
{
    return CreatePseudoConsoleAsUser(INVALID_HANDLE_VALUE, size, hInput, hOutput, dwFlags, phPC);
}

/*
 * @implemented
 */
HRESULT
WINAPI
ResizePseudoConsole(
    _In_ HPCON hPC,
    _In_ COORD size)
{
    PCONDRV_PSEUDO_CONSOLE Console = hPC;
    CONDRV_RESIZE_SIGNAL Signal;

    if ((Console == NULL) || (size.X < 0) || (size.Y < 0))
        return E_INVALIDARG;

    Signal.Signal = CONDRV_PTY_SIGNAL_RESIZE;
    Signal.Width = size.X;
    Signal.Height = size.Y;

    if (!WriteFile(Console->Signal, &Signal, sizeof(Signal), NULL, NULL))
        return HRESULT_FROM_WIN32(GetLastError());

    return S_OK;
}

/*
 * @implemented
 */
VOID
WINAPI
ClosePseudoConsole(
    _In_ HPCON hPC)
{
    PCONDRV_PSEUDO_CONSOLE Console = hPC;

    if (Console == NULL)
        return;

    /* Closing the signal pipe tells conhost to exit */
    ConDrvCloseValid(Console->Signal);
    ConDrvCloseValid(Console->Reference);
    ConDrvCloseValid(Console->HostProcess);

    RtlFreeHeap(RtlGetProcessHeap(), 0, Console);
}

/*
 * @implemented
 */
HRESULT
WINAPI
ReleasePseudoConsole(
    _In_ HPCON hPC)
{
    PCONDRV_PSEUDO_CONSOLE Console = hPC;

    if (Console == NULL)
        return E_INVALIDARG;

    ConDrvCloseValid(Console->Reference);
    Console->Reference = NULL;
    return S_OK;
}

/* EOF */
