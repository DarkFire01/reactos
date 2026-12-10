/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver host registry settings and debugging options
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

static const WCHAR HostServicesKeyPath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF\\Services";
static const WCHAR HostSafeBootKeyPath[] = L"System\\CurrentControlSet\\Control\\SafeBoot\\Option";

/* Set when object tracking is configured; released at shutdown */
static IUMDFStackTracker *g_StackTracker;
static WUDF_OBJECT_TRACKING_SETTINGS g_TrackingSettings;

/* Reads a REG_DWORD from WUDF\Services\<host GUID>; anything else yields the default */
ULONG
NTAPI
HostReadDwordSetting(
    _In_opt_ PCWSTR HostGuid,
    _In_ PCWSTR ValueName,
    _In_ ULONG DefaultValue)
{
    HKEY ServicesKey = NULL;
    HKEY HostKey = NULL;
    ULONG Value = DefaultValue;
    DWORD Data;
    DWORD Type = 0;
    DWORD DataCb = sizeof(Data);
    LONG Error;

    if (HostGuid == NULL)
        return DefaultValue;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, HostServicesKeyPath, 0, KEY_READ, &ServicesKey);
    if (Error == ERROR_SUCCESS)
        Error = RegOpenKeyExW(ServicesKey, HostGuid, 0, KEY_READ, &HostKey);

    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: opening the settings of host %S failed %ld\n", HostGuid, Error);
        goto Exit;
    }

    Error = RegQueryValueExW(HostKey, ValueName, NULL, &Type, (LPBYTE)&Data, &DataCb);
    if (Error == ERROR_SUCCESS && Type == REG_DWORD)
        Value = Data;

Exit:
    if (HostKey != NULL)
        RegCloseKey(HostKey);

    if (ServicesKey != NULL)
        RegCloseKey(ServicesKey);

    return Value;
}

/*
 * HostProcessDbgBreakOnStart holds the number of seconds to wait for a debugger.
 * The top bit also allows a kernel debugger.
 */
VOID
NTAPI
HostBreakOnStart(
    _In_opt_ PCWSTR HostGuid,
    _In_ ULONG TimeoutSeconds)
{
    WudfDebuggerType Type = WudfPlatformUserDebugger;
    ULONG Setting = TimeoutSeconds;

    if (Setting == 0)
        Setting = HostReadDwordSetting(HostGuid, L"HostProcessDbgBreakOnStart", 0);

    if (Setting == 0)
        return;

    if (Setting & 0x80000000)
    {
        Setting &= ~0x80000000;
        Type = WudfPlatformUserOrKernelDebugger;
    }

    HOST_TRACE("WUDFHost: waiting %lu seconds for a %s debugger\n",
               Setting,
               (Type == WudfPlatformUserOrKernelDebugger) ? "user or kernel mode" : "user mode");

    WudfWaitForDebugger(Setting, Type);
}

/* Logs and dumps go to %ProgramData%\Microsoft\WDF\ */
HRESULT
NTAPI
HostGetDiagnosticsRoot(
    _Out_writes_(Cch) PWSTR Buffer,
    _In_ ULONG Cch)
{
    DWORD Needed;

    Needed = ExpandEnvironmentStringsW(L"%ProgramData%\\Microsoft\\WDF\\", Buffer, Cch);
    if (Needed == 0)
        return HRESULT_FROM_WIN32(GetLastError());

    if (Needed > Cch)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    return S_OK;
}

/* Same answer as GetOsSafeBootMode: 0 unless the SafeBoot option key says otherwise */
BOOL
NTAPI
HostQuerySafeBootMode(
    _Out_ PULONG Mode)
{
    HKEY Key;
    DWORD Data = 0;
    DWORD Type = 0;
    DWORD DataCb = sizeof(Data);
    LONG Error;

    *Mode = 0;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, HostSafeBootKeyPath, 0, KEY_QUERY_VALUE, &Key);
    if (Error == ERROR_FILE_NOT_FOUND)
        return TRUE;

    if (Error != ERROR_SUCCESS)
    {
        SetLastError(Error);
        return FALSE;
    }

    Error = RegQueryValueExW(Key, L"OptionValue", NULL, &Type, (LPBYTE)&Data, &DataCb);
    RegCloseKey(Key);

    if (Error == ERROR_FILE_NOT_FOUND)
        return TRUE;

    if (Error != ERROR_SUCCESS)
    {
        SetLastError(Error);
        return FALSE;
    }

    if (Type == REG_DWORD)
        *Mode = Data;

    return TRUE;
}

/* Windows 8 and later wait on the ports from a threadpool, older ones from dedicated threads */
BOOL
NTAPI
HostIsWin8OrLater(VOID)
{
    OSVERSIONINFOEXW Version;
    ULONGLONG Mask = 0;

    ZeroMemory(&Version, sizeof(Version));
    Version.dwOSVersionInfoSize = sizeof(Version);
    Version.dwMajorVersion = 6;
    Version.dwMinorVersion = 2;

    Mask = VerSetConditionMask(Mask, VER_MAJORVERSION, VER_GREATER_EQUAL);
    Mask = VerSetConditionMask(Mask, VER_MINORVERSION, VER_GREATER_EQUAL);
    Mask = VerSetConditionMask(Mask, VER_SERVICEPACKMAJOR, VER_GREATER_EQUAL);
    Mask = VerSetConditionMask(Mask, VER_SERVICEPACKMINOR, VER_GREATER_EQUAL);

    return VerifyVersionInfoW(&Version,
                              VER_MAJORVERSION | VER_MINORVERSION | VER_SERVICEPACKMAJOR | VER_SERVICEPACKMINOR,
                              Mask);
}

/*
 * Hands the per host tracking values to the platform. The object tracker
 * itself comes with the framework objects (D2); until then only the stack
 * tracker reference is kept.
 */
VOID
NTAPI
HostConfigureObjectTracking(
    _In_opt_ PCWSTR HostGuid)
{
    WUDF_OBJECT_TRACKING_SETTINGS Settings;
    IUMDFStackTracker *Tracker;

    Settings.TrackObjects = HostReadDwordSetting(HostGuid, L"TrackObjects", 0);
    Settings.TrackRefCounts = HostReadDwordSetting(HostGuid, L"TrackRefCounts", 0);
    Settings.MaxRefCountChangesToTrack = HostReadDwordSetting(HostGuid, L"MaxRefCountChangesTracked", 256);
    Settings.MaxStackDepthToTrack = HostReadDwordSetting(HostGuid, L"MaxStackDepthTracked", 16);

    if (FAILED(g_Platform->ConfigureObjectTracking(&Settings)))
        return;

    Tracker = g_Platform->GetStackTracker();
    if (Tracker == NULL)
        return;

    if (Settings.TrackObjects)
    {
        HOST_TRACE("WUDFHost: object tracking is not available yet\n");
    }
    else
    {
        Tracker->AddRef();
        g_StackTracker = Tracker;
        g_TrackingSettings = Settings;
    }

    Tracker->Release();
}

VOID
NTAPI
HostCleanupObjectTracking(VOID)
{
    if (g_StackTracker == NULL)
        return;

    g_StackTracker->Release();
    g_StackTracker = NULL;
    ZeroMemory(&g_TrackingSettings, sizeof(g_TrackingSettings));
}
