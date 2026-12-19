/*
 * PROJECT:     ReactOS WPP In-Flight Recorder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User mode WPP recorder that keeps recent trace messages in a memory log
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>
#include <string.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#define NTOS_MODE_USER
#include <ndk/umtypes.h>
#include <ntstatus.h>
#include <strsafe.h>

#define WPPR_DEFAULT_LOG_SIZE   0x1000
#define WPPR_MAX_LOG_SIZE       0x10000
#define WPPR_LOG_HEADER_SIZE    200
#define WPPR_MAX_RECORD_SIZE    256
#define WPPR_LEVEL_VERBOSE      5

#define WPPR_SIGNATURE          0x524C
#define WPPR_SIGNATURE_TIME     0x324C

/* The part of the WPP control block the recorder reads and fills */
typedef struct _WPPR_CONTROL_BLOCK
{
    PVOID Reserved[4];
    LPCGUID ControlGuid;
    PVOID AutoLogContext;
    USHORT AutoLogVerboseEnabled;
    USHORT AutoLogAttachToMiniDump;
} WPPR_CONTROL_BLOCK, *PWPPR_CONTROL_BLOCK;

typedef struct _WPPR_LOG
{
    volatile LONG Sequence;
    GUID ControlGuid;
    ULONG VerboseOn;
    BOOLEAN UseTimeStamp;
    BOOLEAN PreciseTimeStamp;
    ULONG AllocationSize;
    ULONG DataSize;

    /* High word is the offset of the last record, low word the next free offset */
    volatile LONG Cursor;
    PUCHAR Data;
} WPPR_LOG, *PWPPR_LOG;

#include <pshpack1.h>
typedef struct _WPPR_RECORD
{
    USHORT Signature;
    USHORT Size;
    ULONG Sequence;
    USHORT PreviousOffset;
    USHORT MessageNumber;
    GUID MessageGuid;
} WPPR_RECORD, *PWPPR_RECORD;
#include <poppack.h>

typedef struct _WPPR_SETTINGS
{
    ULONG LogSize;
    ULONG ForceLogsInMiniDump;
    ULONG VerboseOn;
    ULONG DisableLog;
    ULONG UseTimeStamp;
    ULONG PreciseTimeStamp;
} WPPR_SETTINGS, *PWPPR_SETTINGS;

static
VOID
WpprQueryDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Inout_ PULONG Value)
{
    DWORD Size = sizeof(*Value);
    DWORD Type;
    ULONG Data;

    if (RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Data, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD)
    {
        *Value = Data;
    }
}

/* Reads the Parameters subkey of the driver key, or leaves the defaults */
static
VOID
WpprReadSettings(
    _In_opt_ PCWSTR KeyPath,
    _Out_ PWPPR_SETTINGS Settings)
{
    HKEY DriverKey;
    HKEY ParametersKey;
    ULONG Pages = 0;

    Settings->LogSize = WPPR_DEFAULT_LOG_SIZE;
    Settings->ForceLogsInMiniDump = 1;
    Settings->VerboseOn = 0;
    Settings->DisableLog = 0;
    Settings->UseTimeStamp = 2;
    Settings->PreciseTimeStamp = 2;

    if (!KeyPath)
        return;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ, &DriverKey) != ERROR_SUCCESS)
        return;

    if (RegOpenKeyExW(DriverKey, L"Parameters", 0, KEY_READ, &ParametersKey) == ERROR_SUCCESS)
    {
        WpprQueryDword(ParametersKey, L"VerboseOn", &Settings->VerboseOn);
        WpprQueryDword(ParametersKey, L"ForceLogsInMiniDump", &Settings->ForceLogsInMiniDump);
        WpprQueryDword(ParametersKey, L"PerDriverDisableIFR", &Settings->DisableLog);
        WpprQueryDword(ParametersKey, L"WppRecorder_UseTimeStamp", &Settings->UseTimeStamp);
        WpprQueryDword(ParametersKey, L"WppRecorder_PreciseTimeStamp", &Settings->PreciseTimeStamp);

        WpprQueryDword(ParametersKey, L"LogPages", &Pages);
        if (Pages)
            Settings->LogSize = Pages << 12;

        Settings->LogSize = min(max(Settings->LogSize, WPPR_DEFAULT_LOG_SIZE), WPPR_MAX_LOG_SIZE);
        RegCloseKey(ParametersKey);
    }

    RegCloseKey(DriverKey);
}

/**
 * @brief Starts the memory log of a WPP control block.
 *
 * @param[in] DriverObject
 * The UMDF driver, whose RegistryPath is then the full driver key. Without one
 * RegistryPath names a service under CurrentControlSet\Services.
 */
VOID
WINAPI
WppAutoLogStart(
    _Inout_ PWPPR_CONTROL_BLOCK ControlBlock,
    _In_opt_ PVOID DriverObject,
    _In_opt_ PCUNICODE_STRING RegistryPath)
{
    WCHAR ServicePath[MAX_PATH];
    WPPR_SETTINGS Settings;
    PCWSTR KeyPath = NULL;
    PWPPR_LOG Log;
    ULONG Mode;

    ControlBlock->AutoLogContext = NULL;

    if (DriverObject)
    {
        /* A UMDF driver key always holds a driver name after its last separator */
        if (!RegistryPath || !RegistryPath->Buffer || !wcsrchr(RegistryPath->Buffer, L'\\'))
            return;

        KeyPath = RegistryPath->Buffer;
    }
    else if (RegistryPath && RegistryPath->Buffer)
    {
        if (FAILED(StringCchPrintfW(ServicePath,
                                    ARRAYSIZE(ServicePath),
                                    L"%s\\%s",
                                    L"System\\CurrentControlSet\\Services",
                                    RegistryPath->Buffer)))
        {
            return;
        }

        KeyPath = ServicePath;
    }

    WpprReadSettings(KeyPath, &Settings);
    if (Settings.DisableLog)
        return;

    ControlBlock->AutoLogVerboseEnabled = (USHORT)Settings.VerboseOn;
    ControlBlock->AutoLogAttachToMiniDump = (USHORT)Settings.ForceLogsInMiniDump;

    if (Settings.LogSize < WPPR_LOG_HEADER_SIZE)
        return;

    Log = HeapAlloc(GetProcessHeap(),
                    HEAP_ZERO_MEMORY,
                    sizeof(*Log) + Settings.LogSize - WPPR_LOG_HEADER_SIZE);
    if (!Log)
        return;

    Log->AllocationSize = sizeof(*Log) + Settings.LogSize - WPPR_LOG_HEADER_SIZE;
    Log->DataSize = Settings.LogSize - WPPR_LOG_HEADER_SIZE;
    Log->Data = (PUCHAR)(Log + 1);
    Log->VerboseOn = Settings.VerboseOn;
    if (ControlBlock->ControlGuid)
        Log->ControlGuid = *ControlBlock->ControlGuid;

    /* 1 turns time stamps on, 2 leaves them off; the precise clock only with 1 */
    Mode = Settings.UseTimeStamp;
    Log->UseTimeStamp = (Mode == 1);
    Log->PreciseTimeStamp = (Mode == 1 && Settings.PreciseTimeStamp == 1);

    ControlBlock->AutoLogContext = Log;
}

VOID
WINAPI
WppAutoLogStop(
    _Inout_ PWPPR_CONTROL_BLOCK ControlBlock)
{
    if (ControlBlock->AutoLogContext)
        HeapFree(GetProcessHeap(), 0, ControlBlock->AutoLogContext);

    ControlBlock->AutoLogContext = NULL;
}

PVOID
WINAPI
WppAutoLogGetDefaultHandle(
    _In_ PWPPR_CONTROL_BLOCK ControlBlock)
{
    return ControlBlock->AutoLogContext;
}

/**
 * @brief Writes one message into the log.
 *
 * The variable arguments are pointer and length pairs ending with a NULL pointer.
 */
NTSTATUS
__cdecl
WppAutoLogTrace(
    _In_opt_ PVOID AutoLogContext,
    _In_ UCHAR Level,
    _In_ ULONG Flags,
    _In_ LPCGUID MessageGuid,
    _In_ USHORT MessageNumber,
    ...)
{
    PWPPR_LOG Log = AutoLogContext;
    PWPPR_RECORD Record;
    FILETIME Time = {0};
    ULONG HeaderSize;
    ULONG PayloadSize = 0;
    ULONG RecordSize;
    ULONG Limit;
    LONG Old;
    LONG New;
    USHORT Offset;
    PUCHAR Write;
    va_list Args;
    PVOID Source;
    SIZE_T Length;

    UNREFERENCED_PARAMETER(Flags);

    if (!Log)
        return STATUS_UNSUCCESSFUL;

    /* Verbose messages are kept only when the driver asked for them */
    if (!Log->VerboseOn && Level == WPPR_LEVEL_VERBOSE)
    {
        InterlockedIncrement(&Log->Sequence);
        return STATUS_UNSUCCESSFUL;
    }

    va_start(Args, MessageNumber);
    while ((Source = va_arg(Args, PVOID)) != NULL)
    {
        Length = va_arg(Args, SIZE_T);
        PayloadSize += (USHORT)Length;
    }
    va_end(Args);

    HeaderSize = sizeof(*Record) + (Log->UseTimeStamp ? sizeof(Time) : 0);
    RecordSize = (HeaderSize + PayloadSize + 3) & ~3;
    Limit = min(Log->DataSize, WPPR_MAX_RECORD_SIZE);
    if (RecordSize > Limit)
    {
        InterlockedIncrement(&Log->Sequence);
        return STATUS_UNSUCCESSFUL;
    }

    /* Claim space, going back to the start once the end is reached */
    do
    {
        Old = Log->Cursor;
        Offset = LOWORD(Old);
        if ((ULONG)Offset + RecordSize > Log->DataSize)
            Offset = 0;

        New = MAKELONG(Offset + RecordSize, Offset);
    } while (InterlockedCompareExchange(&Log->Cursor, New, Old) != Old);

    Record = (PWPPR_RECORD)(Log->Data + Offset);
    Record->Size = (USHORT)RecordSize;
    Record->PreviousOffset = HIWORD(Old);
    Record->MessageNumber = MessageNumber;
    Record->Sequence = InterlockedIncrement(&Log->Sequence);
    Record->MessageGuid = *MessageGuid;

    Write = (PUCHAR)(Record + 1);
    if (Log->UseTimeStamp)
    {
        Record->Signature = WPPR_SIGNATURE_TIME;
        if (Log->PreciseTimeStamp)
            GetSystemTimePreciseAsFileTime(&Time);
        else
            GetSystemTimeAsFileTime(&Time);

        CopyMemory(Write, &Time, sizeof(Time));
        Write += sizeof(Time);
    }
    else
    {
        Record->Signature = WPPR_SIGNATURE;
    }

    va_start(Args, MessageNumber);
    while ((Source = va_arg(Args, PVOID)) != NULL)
    {
        Length = va_arg(Args, SIZE_T);
        if (Length)
        {
            CopyMemory(Write, Source, Length);
            Write += Length;
        }
    }
    va_end(Args);

    return STATUS_SUCCESS;
}

/**
 * @brief Hands out the log of a control block so it can go into a dump.
 */
NTSTATUS
WINAPI
imp_WppRecorderLogDumpLiveData(
    _In_ PWPPR_CONTROL_BLOCK ControlBlock,
    _In_opt_ PVOID RecorderLog,
    _Out_ PVOID *Buffer,
    _Out_ PULONG Size,
    _Out_ GUID *ControlGuid)
{
    PWPPR_LOG Log = ControlBlock->AutoLogContext;

    if (RecorderLog || !Log)
        return STATUS_UNSUCCESSFUL;

    *Buffer = Log;
    *Size = Log->AllocationSize;
    *ControlGuid = Log->ControlGuid;
    return STATUS_SUCCESS;
}
