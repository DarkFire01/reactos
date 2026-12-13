/*
 * PROJECT:     ReactOS Kernel32
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Out of box experience completion state
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <k32.h>

#define NDEBUG
#include <debug.h>

typedef VOID (CALLBACK *K32_OOBE_COMPLETED_CALLBACK)(_In_opt_ PVOID CallbackContext);

typedef struct _K32_OOBE_WAIT
{
    K32_OOBE_COMPLETED_CALLBACK Callback;
    PVOID Context;
    PVOID Subscription;
} K32_OOBE_WAIT, *PK32_OOBE_WAIT;

/* Published once setup or the first user logon finishes */
static const ULONGLONG K32OobeDoneStateName = 0x41960B29A3BC0C75ULL;
static const ULONGLONG K32OobeLogonDoneStateName = 0x0D83063EA3BC2475ULL;

static BOOL K32OobeConfigRead;
static BOOL K32OobeWnfSupported;
static BOOL K32OobeNameChosen;
static WNF_STATE_NAME K32OobeStateName;

static
BOOL
K32ReadMachineDword(
    _In_ PCWSTR SubKey,
    _In_ PCWSTR ValueName,
    _Out_ PDWORD Value)
{
    HKEY Key = NULL;
    DWORD Data = 0;
    DWORD Size = sizeof(Data);
    LSTATUS Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SubKey, 0, KEY_QUERY_VALUE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegQueryValueExW(Key, ValueName, NULL, NULL, (LPBYTE)&Data, &Size);
        RegCloseKey(Key);
    }

    if (Error != ERROR_SUCCESS)
    {
        SetLastError(Error);
        return FALSE;
    }

    *Value = Data;
    return TRUE;
}

static
BOOL
K32IsMissingKeyError(VOID)
{
    DWORD Error = GetLastError();

    return (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND);
}

static
DWORD
K32QueryLicenseDword(
    _In_ PCWSTR Name)
{
    UNICODE_STRING ValueName;
    ULONG Value = 0;
    ULONG Size = sizeof(Value);

    RtlInitUnicodeString(&ValueName, Name);
    if (!NT_SUCCESS(NtQueryLicenseValue(&ValueName, NULL, &Value, sizeof(Value), &Size)))
        return 0;

    return Value;
}

static
BOOL
K32IsOobeSupported(VOID)
{
    /* A SKU can opt out of the first run experience altogether */
    return (K32QueryLicenseDword(L"Kernel-SkipOOBE") == 0);
}

/**
 * @brief
 * Reads once whether setup publishes OOBE completion through WNF.
 */
static
BOOL
K32ReadOobeConfig(VOID)
{
    DWORD Value = 0;

    if (K32OobeConfigRead)
        return TRUE;

    if (!K32ReadMachineDword(L"SYSTEM\\Setup", L"SetupSupported", &Value))
    {
        if (!K32IsMissingKeyError())
            return FALSE;
        SetLastError(ERROR_SUCCESS);
    }

    if (Value == 0)
    {
        if (!K32ReadMachineDword(L"Software\\Microsoft\\Shell\\Oobe", L"OobeCompleteWnfSupported", &Value))
        {
            if (!K32IsMissingKeyError())
                return FALSE;
            SetLastError(ERROR_SUCCESS);
        }
    }

    K32OobeWnfSupported = (Value != 0);
    K32OobeConfigRead = TRUE;
    return TRUE;
}

/**
 * @brief
 * Picks the state name: headless machines and real servers finish OOBE during
 * setup, everything else at the first user logon.
 */
static
BOOL
K32ChooseOobeStateName(VOID)
{
    OSVERSIONINFOEXW Version;
    DWORD Headless = 0;
    BOOL Server = FALSE;
    ULONGLONG Name;

    if (K32OobeNameChosen)
        return TRUE;

    if (!K32ReadMachineDword(L"SYSTEM\\CurrentControlSet\\Control\\WinInit", L"Headless", &Headless))
        return FALSE;

    RtlZeroMemory(&Version, sizeof(Version));
    Version.dwOSVersionInfoSize = sizeof(Version);
    if (!GetVersionExW((LPOSVERSIONINFOW)&Version))
        return FALSE;

    if (Version.wProductType == VER_NT_DOMAIN_CONTROLLER || Version.wProductType == VER_NT_SERVER)
        Server = (K32QueryLicenseDword(L"OOBE-ServerIsClient") == 0);

    Name = (Headless || Server) ? K32OobeDoneStateName : K32OobeLogonDoneStateName;
    RtlCopyMemory(&K32OobeStateName, &Name, sizeof(K32OobeStateName));
    K32OobeNameChosen = TRUE;
    return TRUE;
}

static
NTSTATUS
NTAPI
K32OobeQueryCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    PBOOL Complete = CallbackContext;

    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(ChangeStamp);
    UNREFERENCED_PARAMETER(TypeId);

    *Complete = (Length == sizeof(ULONG) && *(const ULONG *)Buffer != 0);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
K32OobeWaitCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    PK32_OOBE_WAIT Wait = CallbackContext;

    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(ChangeStamp);
    UNREFERENCED_PARAMETER(TypeId);

    if (Length == sizeof(ULONG) && *(const ULONG *)Buffer == 1)
        Wait->Callback(Wait->Context);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reports whether the out of box experience has finished.
 */
BOOL
WINAPI
OOBEComplete(
    _Out_ PBOOL IsOOBEComplete)
{
    WNF_CHANGE_STAMP Stamp = 0;
    BOOL Complete = FALSE;
    NTSTATUS Status;

    if (!IsOOBEComplete)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!K32IsOobeSupported())
    {
        *IsOOBEComplete = TRUE;
        return TRUE;
    }

    if (!K32ReadOobeConfig())
        return FALSE;

    if (!K32OobeWnfSupported)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    if (!K32ChooseOobeStateName())
        return FALSE;

    Status = RtlQueryWnfStateData(&Stamp, K32OobeStateName, K32OobeQueryCallback, &Complete, NULL);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    *IsOOBEComplete = Complete;
    return TRUE;
}

/**
 * @brief
 * Calls back once the out of box experience finishes. Fails with
 * ERROR_ALREADY_REGISTERED when it already has.
 */
BOOL
WINAPI
RegisterWaitUntilOOBECompleted(
    _In_ K32_OOBE_COMPLETED_CALLBACK OOBECompletedCallback,
    _In_opt_ PVOID CallbackContext,
    _Out_ PVOID *WaitHandle)
{
    WNF_CHANGE_STAMP Stamp = 0;
    BOOL Complete = FALSE;
    PK32_OOBE_WAIT Wait;
    NTSTATUS Status;

    if (!OOBECompletedCallback || !WaitHandle)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!K32ReadOobeConfig())
        return FALSE;

    if (!K32OobeWnfSupported)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    if (!K32ChooseOobeStateName())
        return FALSE;

    Status = RtlQueryWnfStateData(&Stamp, K32OobeStateName, K32OobeQueryCallback, &Complete, NULL);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    if (Complete)
    {
        SetLastError(ERROR_ALREADY_REGISTERED);
        return FALSE;
    }

    Wait = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Wait));
    if (!Wait)
    {
        BaseSetLastNTError(STATUS_NO_MEMORY);
        return FALSE;
    }

    Wait->Callback = OOBECompletedCallback;
    Wait->Context = CallbackContext;
    Wait->Subscription = NULL;

    Status = RtlSubscribeWnfStateChangeNotification(&Wait->Subscription,
                                                    K32OobeStateName,
                                                    Stamp,
                                                    K32OobeWaitCallback,
                                                    Wait,
                                                    NULL,
                                                    0);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Wait);
        BaseSetLastNTError(Status);
        return FALSE;
    }

    *WaitHandle = Wait;
    return TRUE;
}

/**
 * @brief
 * Cancels a wait set up by RegisterWaitUntilOOBECompleted.
 */
BOOL
WINAPI
UnregisterWaitUntilOOBECompleted(
    _In_ PVOID WaitHandle)
{
    PK32_OOBE_WAIT Wait = WaitHandle;
    NTSTATUS Status;

    if (!Wait)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Status = RtlUnsubscribeWnfStateChangeNotification(Wait->Subscription);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Wait);
    return TRUE;
}

/* EOF */
