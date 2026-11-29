/*
 * PROJECT:     ReactOS WPP Recorder for user mode drivers
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     In-flight trace log the WPP code of a driver writes into
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A driver keeps one log in a ring buffer of its own process. Its settings
 * come from the Parameters key of its service. A log owned by a driver
 * framework is not available, there is no framework host to provide it.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <subauth.h>
#include <strsafe.h>

#define WPP_LOG_DEFAULT_SIZE    0x1000
#define WPP_LOG_MAXIMUM_SIZE    0x10000
#define WPP_LOG_PAGE_SHIFT      12
#define WPP_RECORD_MAXIMUM      256
#define WPP_RECORD_SIGNATURE    0x524C
#define WPP_LEVEL_VERBOSE       5

#define WPP_STATUS_UNSUCCESSFUL ((LONG)0xC0000001L)

/* The part of the driver's WPP control block the recorder fills in */
typedef struct _WPP_AUTOLOG_CONTROL
{
    UCHAR Reserved[40];
    PVOID AutoLogContext;
    USHORT AutoLogVerboseEnabled;
    USHORT AutoLogAttachToMiniDump;
} WPP_AUTOLOG_CONTROL, *PWPP_AUTOLOG_CONTROL;

typedef struct _WPP_RECORD_HEADER
{
    USHORT Signature;
    USHORT Size;
    ULONG Sequence;
    USHORT Reserved;
    USHORT MessageNumber;
    GUID MessageGuid;
} WPP_RECORD_HEADER, *PWPP_RECORD_HEADER;

typedef struct _WPP_RECORDER_LOG
{
    CHAR Name[16];
    BOOL Verbose;
    ULONG BufferSize;
    volatile LONG Offset;
    volatile LONG Sequence;
    volatile LONG Dropped;
    UCHAR Buffer[ANYSIZE_ARRAY];
} WPP_RECORDER_LOG, *PWPP_RECORDER_LOG;

static
VOID
WppReadSettings(
    _In_opt_ PCWSTR ServiceName,
    _Out_ PULONG BufferSize,
    _Out_ PDWORD AttachToMiniDump,
    _Out_ PDWORD Verbose)
{
    WCHAR Path[MAX_PATH];
    DWORD Type, Size, Value;
    HKEY Key;

    *BufferSize = WPP_LOG_DEFAULT_SIZE;
    *AttachToMiniDump = TRUE;
    *Verbose = FALSE;

    if (!ServiceName ||
        FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path),
                                L"System\\CurrentControlSet\\Services\\%s\\Parameters", ServiceName)))
    {
        return;
    }

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return;

    Size = sizeof(Value);
    if (RegQueryValueExW(Key, L"VerboseOn", NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD)
    {
        *Verbose = Value;
    }

    Size = sizeof(Value);
    if (RegQueryValueExW(Key, L"ForceLogsInMiniDump", NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD)
    {
        *AttachToMiniDump = Value;
    }

    /* The size is given in pages, from one page up to sixteen */
    Size = sizeof(Value);
    if (RegQueryValueExW(Key, L"LogPages", NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD)
    {
        *BufferSize = Value << WPP_LOG_PAGE_SHIFT;
        if (*BufferSize > WPP_LOG_MAXIMUM_SIZE)
            *BufferSize = WPP_LOG_MAXIMUM_SIZE;
        else if (*BufferSize < WPP_LOG_DEFAULT_SIZE)
            *BufferSize = WPP_LOG_DEFAULT_SIZE;
    }

    RegCloseKey(Key);
}

/**
 * @brief Creates the default log of a driver.
 *
 * @param[in,out] Control
 * The WPP control block of the driver, receives the log.
 *
 * @param[in] DriverGlobals
 * The framework globals of the driver, NULL for a driver without a framework.
 *
 * @param[in] ServiceName
 * The service name of the driver, its settings are read from there.
 */
VOID
WINAPI
WppAutoLogStart(
    _Inout_ PWPP_AUTOLOG_CONTROL Control,
    _In_opt_ PVOID DriverGlobals,
    _In_opt_ const UNICODE_STRING *ServiceName)
{
    PWPP_RECORDER_LOG Log;
    ULONG BufferSize;
    DWORD AttachToMiniDump, Verbose;

    Control->AutoLogContext = NULL;

    /* A framework log would come from the framework host */
    if (DriverGlobals)
        return;

    WppReadSettings(ServiceName ? ServiceName->Buffer : NULL, &BufferSize, &AttachToMiniDump, &Verbose);
    Control->AutoLogVerboseEnabled = (USHORT)Verbose;
    Control->AutoLogAttachToMiniDump = (USHORT)AttachToMiniDump;

    Log = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(WPP_RECORDER_LOG, Buffer[BufferSize]));
    if (!Log)
        return;

    StringCchCopyA(Log->Name, ARRAYSIZE(Log->Name), "WppRecorderLog");
    Log->Verbose = (Verbose != 0);
    Log->BufferSize = BufferSize;

    Control->AutoLogContext = Log;
}

VOID
WINAPI
WppAutoLogStop(
    _Inout_ PWPP_AUTOLOG_CONTROL Control)
{
    if (Control->AutoLogContext)
        HeapFree(GetProcessHeap(), 0, Control->AutoLogContext);

    Control->AutoLogContext = NULL;
}

PVOID
WINAPI
WppAutoLogGetDefaultHandle(
    _In_ PWPP_AUTOLOG_CONTROL Control)
{
    return Control->AutoLogContext;
}

/**
 * @brief Adds one message to a log.
 *
 * @param[in] MessageLevel
 * Verbose messages go in only when the log was started with VerboseOn.
 *
 * @remarks
 * The arguments after MessageNumber are pairs of a data pointer and its
 * SIZE_T length, ended by a NULL pointer.
 *
 * @return 0, or STATUS_UNSUCCESSFUL when there is no log or the message is dropped.
 */
LONG
__cdecl
WppAutoLogTrace(
    _In_opt_ PVOID AutoLogContext,
    _In_ UCHAR MessageLevel,
    _In_ ULONG MessageFlags,
    _In_ LPCGUID MessageGuid,
    _In_ USHORT MessageNumber,
    ...)
{
    PWPP_RECORDER_LOG Log = AutoLogContext;
    PWPP_RECORD_HEADER Record;
    ULONG Payload = 0, Size, Limit;
    LONG Start, Current, Next;
    PUCHAR Write;
    va_list Args;
    PVOID Data;
    SIZE_T Length;

    UNREFERENCED_PARAMETER(MessageFlags);

    if (!Log)
        return WPP_STATUS_UNSUCCESSFUL;

    if (!Log->Verbose && MessageLevel == WPP_LEVEL_VERBOSE)
    {
        InterlockedIncrement(&Log->Dropped);
        return WPP_STATUS_UNSUCCESSFUL;
    }

    va_start(Args, MessageNumber);
    while ((Data = va_arg(Args, PVOID)) != NULL)
    {
        Length = va_arg(Args, SIZE_T);
        Payload += (USHORT)Length;
    }
    va_end(Args);

    Size = sizeof(*Record) + ((Payload + 3) & ~3);
    Limit = min(Log->BufferSize, WPP_RECORD_MAXIMUM);
    if (Size > Limit)
    {
        InterlockedIncrement(&Log->Dropped);
        return WPP_STATUS_UNSUCCESSFUL;
    }

    /* Claim the space, a record that would pass the end starts over at the front */
    do
    {
        Current = Log->Offset;
        Start = ((ULONG)Current + Size > Log->BufferSize) ? 0 : Current;
        Next = Start + Size;
    } while (InterlockedCompareExchange(&Log->Offset, Next, Current) != Current);

    Record = (PWPP_RECORD_HEADER)&Log->Buffer[Start];
    Record->Signature = WPP_RECORD_SIGNATURE;
    Record->Size = (USHORT)Size;
    Record->Sequence = (ULONG)InterlockedIncrement(&Log->Sequence);
    Record->Reserved = 0;
    Record->MessageNumber = MessageNumber;
    Record->MessageGuid = *MessageGuid;

    Write = (PUCHAR)(Record + 1);
    va_start(Args, MessageNumber);
    while ((Data = va_arg(Args, PVOID)) != NULL)
    {
        Length = va_arg(Args, SIZE_T);
        CopyMemory(Write, Data, (USHORT)Length);
        Write += (USHORT)Length;
    }
    va_end(Args);

    return 0;
}
