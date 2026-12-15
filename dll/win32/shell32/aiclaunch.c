/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Client of the AppInfo service for elevated launches
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#define WIN32_NO_STATUS
#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winsvc.h>
#include <winbase_undoc.h>
#include <rpc.h>

#include <appinfo_c.h>

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(exec);

/* RAiLaunchAdminProcess StartFlags */
#define AIC_START_PRIVATE_BINDING   0x00000400

static RPC_BINDING_HANDLE AicSharedBinding;

/* Version 3 security QOS, with the server SID, as the public SDK lays it out */
typedef struct _AIC_SECURITY_QOS
{
    ULONG Version;
    ULONG Capabilities;
    ULONG IdentityTracking;
    ULONG ImpersonationType;
    ULONG AdditionalSecurityInfoType;
    PVOID AdditionalSecurityInfo;
    PVOID Sid;
} AIC_SECURITY_QOS;

void __RPC_FAR * __RPC_USER
MIDL_user_allocate(SIZE_T Length)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length);
}

void __RPC_USER
MIDL_user_free(void __RPC_FAR *Buffer)
{
    HeapFree(GetProcessHeap(), 0, Buffer);
}

/**
 * @brief Binds to AppInfo over ncalrpc, letting the endpoint mapper find its endpoint.
 */
static
RPC_STATUS
AicCreateBinding(
    _Out_ RPC_BINDING_HANDLE *Binding)
{
    AIC_SECURITY_QOS Qos = { 0 };
    BYTE SystemSid[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(SystemSid);
    RPC_WSTR StringBinding = NULL;
    RPC_BINDING_HANDLE Handle = NULL;
    RPC_STATUS Status;

    *Binding = NULL;

    Status = RpcStringBindingComposeW((RPC_WSTR)L"201ef99a-7fa0-444c-9399-19ba84f12a1a",
                                      (RPC_WSTR)L"ncalrpc",
                                      NULL,
                                      NULL,
                                      NULL,
                                      &StringBinding);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcBindingFromStringBindingW(StringBinding, &Handle);
    RpcStringFreeW(&StringBinding);
    if (Status != RPC_S_OK)
        return Status;

    /* Only the local system account may serve this interface */
    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, SystemSid, &SidSize))
    {
        Status = GetLastError();
        RpcBindingFree(&Handle);
        return Status;
    }

    Qos.Version = 3;
    Qos.Capabilities = RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH;
    Qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    Qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    Qos.Sid = SystemSid;

    Status = RpcBindingSetAuthInfoExW(Handle,
                                      NULL,
                                      RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
                                      RPC_C_AUTHN_WINNT,
                                      NULL,
                                      RPC_C_AUTHZ_NONE,
                                      (RPC_SECURITY_QOS *)&Qos);
    if (Status != RPC_S_OK)
    {
        /* ncalrpc carries the caller identity without a security package */
        WARN("RpcBindingSetAuthInfoExW failed %lu, using the plain binding\n", Status);
    }

    *Binding = Handle;
    return RPC_S_OK;
}

/**
 * @brief Starts AppInfo and waits up to five seconds for it to run.
 */
static
DWORD
AicStartService(VOID)
{
    SERVICE_STATUS Status = { 0 };
    SC_HANDLE Manager;
    SC_HANDLE Service;
    DWORD Error = ERROR_TIMEOUT;
    ULONG Tries;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return GetLastError();

    Service = OpenServiceW(Manager, L"AppInfo", SERVICE_START | SERVICE_QUERY_STATUS);
    if (!Service)
    {
        Error = GetLastError();
        CloseServiceHandle(Manager);
        return Error;
    }

    if (!StartServiceW(Service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
    {
        Error = GetLastError();
        goto Done;
    }

    for (Tries = 0; Tries <= 10; Tries++)
    {
        if (!QueryServiceStatus(Service, &Status))
        {
            Error = GetLastError();
            break;
        }
        if (Status.dwCurrentState == SERVICE_RUNNING)
        {
            Error = ERROR_SUCCESS;
            break;
        }
        if (Status.dwCurrentState == SERVICE_STOPPED)
        {
            Error = Status.dwWin32ExitCode;
            break;
        }
        Sleep(500);
    }

Done:
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
    return Error;
}

/**
 * @brief Names the window station and desktop of the calling thread as "WinSta\Desktop".
 */
static
DWORD
AicGetDesktopName(
    _In_opt_ PCWSTR Requested,
    _Out_ PWSTR *Desktop)
{
    HWINSTA Station = GetProcessWindowStation();
    HDESK Thread = GetThreadDesktop(GetCurrentThreadId());
    DWORD StationBytes = 0;
    DWORD DesktopBytes = 0;
    PWSTR Name;

    *Desktop = NULL;

    if (Requested && *Requested)
    {
        *Desktop = (PWSTR)Requested;
        return ERROR_SUCCESS;
    }

    GetUserObjectInformationW(Station, UOI_NAME, NULL, 0, &StationBytes);
    GetUserObjectInformationW(Thread, UOI_NAME, NULL, 0, &DesktopBytes);

    Name = LocalAlloc(LPTR, StationBytes + DesktopBytes + sizeof(WCHAR));
    if (!Name)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!GetUserObjectInformationW(Station, UOI_NAME, Name, StationBytes, &StationBytes) ||
        !GetUserObjectInformationW(Thread,
                                   UOI_NAME,
                                   Name + StationBytes / sizeof(WCHAR),
                                   DesktopBytes,
                                   &DesktopBytes))
    {
        DWORD Error = GetLastError();

        LocalFree(Name);
        return Error;
    }

    /* The station name ends in a NUL that becomes the separator */
    Name[StationBytes / sizeof(WCHAR) - 1] = L'\\';
    *Desktop = Name;
    return ERROR_SUCCESS;
}

static
BOOL
AicShouldRetry(
    _In_ DWORD Error)
{
    switch (Error)
    {
        case RPC_S_NO_ENDPOINT_FOUND:
        case RPC_S_UNKNOWN_IF:
        case RPC_S_SERVER_UNAVAILABLE:
        case EPT_S_NOT_REGISTERED:
            return TRUE;
    }
    return FALSE;
}

static
DWORD
AicCallLaunch(
    _In_ RPC_BINDING_HANDLE Binding,
    _In_opt_ PWSTR ExecutablePath,
    _In_opt_ PWSTR CommandLine,
    _In_ DWORD StartFlags,
    _In_ DWORD CreationFlags,
    _In_ PWSTR CurrentDirectory,
    _In_ PWSTR Desktop,
    _In_ APPINFO_STARTUP_DATA *StartupData,
    _In_opt_ HWND Window,
    _Out_ APPINFO_PROCESS_DATA *ProcessData,
    _Out_ long *Reason)
{
    DWORD Error;

    RpcTryExcept
    {
        Error = RAiLaunchAdminProcess(Binding,
                                      ExecutablePath,
                                      CommandLine,
                                      StartFlags,
                                      CreationFlags,
                                      CurrentDirectory,
                                      Desktop,
                                      StartupData,
                                      (ULONG_PTR)Window,
                                      INFINITE,
                                      ProcessData,
                                      Reason);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;

    return Error;
}

/**
 * @brief Asks AppInfo to start a process elevated for the caller, prompting as policy says.
 *
 * @param[in] StartFlags
 * 1 forces elevation, as the runas verb does.
 */
DWORD
WINAPI
SHELL_AicLaunchAdminProcess(
    _In_opt_ PCWSTR ExecutablePath,
    _In_opt_ PWSTR CommandLine,
    _In_ DWORD StartFlags,
    _In_ DWORD CreationFlags,
    _In_opt_ PCWSTR CurrentDirectory,
    _In_opt_ HWND Window,
    _In_ LPSTARTUPINFOW StartupInfo,
    _Out_ LPPROCESS_INFORMATION ProcessInfo,
    _Out_opt_ PULONG Reason)
{
    APPINFO_STARTUP_DATA StartupData = { 0 };
    APPINFO_PROCESS_DATA ProcessData = { 0 };
    RPC_BINDING_HANDLE Binding = NULL;
    BOOL PrivateBinding = (StartFlags & AIC_START_PRIVATE_BINDING) != 0;
    WCHAR Directory[MAX_PATH];
    PWSTR Desktop = NULL;
    HWND Root = NULL;
    BOOL Disabled = FALSE;
    long ElevationReason = 6;
    ULONG Starts = 0;
    DWORD Error;

    RtlZeroMemory(ProcessInfo, sizeof(*ProcessInfo));
    StartFlags &= ~AIC_START_PRIVATE_BINDING;

    if (!AicSharedBinding || PrivateBinding)
    {
        Error = AicCreateBinding(&Binding);
        if (Error != RPC_S_OK)
            goto Done;

        if (!PrivateBinding)
        {
            if (InterlockedCompareExchangePointer(&AicSharedBinding, Binding, NULL) != NULL)
                RpcBindingFree(&Binding);
            Binding = NULL;
        }
    }

    StartupData.Title = StartupInfo->lpTitle;
    StartupData.X = StartupInfo->dwX;
    StartupData.Y = StartupInfo->dwY;
    StartupData.XSize = StartupInfo->dwXSize;
    StartupData.YSize = StartupInfo->dwYSize;
    StartupData.XCountChars = StartupInfo->dwXCountChars;
    StartupData.YCountChars = StartupInfo->dwYCountChars;
    StartupData.FillAttribute = StartupInfo->dwFillAttribute;
    StartupData.Flags = StartupInfo->dwFlags;
    StartupData.ShowWindow = StartupInfo->wShowWindow;

    /* A monitor handle means nothing in AppInfo, so pass a point on it */
    if (StartupInfo->dwFlags & STARTF_HASSHELLDATA)
    {
        MONITORINFO Monitor = { sizeof(Monitor) };

        if (GetMonitorInfoW((HMONITOR)StartupInfo->hStdOutput, &Monitor))
        {
            StartupData.MonitorPoint.x = Monitor.rcMonitor.left + 1;
            StartupData.MonitorPoint.y = Monitor.rcMonitor.top + 1;
        }
    }

    if (!CurrentDirectory)
    {
        if (!GetCurrentDirectoryW(ARRAYSIZE(Directory), Directory))
        {
            Error = GetLastError();
            goto Done;
        }
        CurrentDirectory = Directory;
    }

    Error = AicGetDesktopName(StartupInfo->lpDesktop, &Desktop);
    if (Error != ERROR_SUCCESS)
        goto Done;

    /* Keep the owner from taking input while the prompt is up */
    if (Window)
    {
        Root = GetAncestor(Window, GA_ROOT);
        if (Root && !EnableWindow(Root, FALSE))
            Disabled = TRUE;
    }

    for (;;)
    {
        Error = AicCallLaunch(Binding ? Binding : AicSharedBinding,
                              (PWSTR)ExecutablePath,
                              CommandLine,
                              StartFlags,
                              CreationFlags,
                              (PWSTR)CurrentDirectory,
                              Desktop,
                              &StartupData,
                              Window,
                              &ProcessData,
                              &ElevationReason);
        if (Error == ERROR_SUCCESS || !AicShouldRetry(Error))
            break;

        if (Starts > 1)
        {
            Error = ERROR_SERVICE_CANNOT_ACCEPT_CTRL;
            break;
        }
        Starts++;

        Error = AicStartService();
        if (Error != ERROR_SUCCESS)
            break;
    }

    if (Error == ERROR_SUCCESS)
    {
        ProcessInfo->hProcess = (HANDLE)(ULONG_PTR)ProcessData.ProcessHandle;
        ProcessInfo->hThread = (HANDLE)(ULONG_PTR)ProcessData.ThreadHandle;
        ProcessInfo->dwProcessId = ProcessData.ProcessId;
        ProcessInfo->dwThreadId = ProcessData.ThreadId;
    }
    else
    {
        if (ProcessData.ProcessHandle)
            CloseHandle((HANDLE)(ULONG_PTR)ProcessData.ProcessHandle);
        if (ProcessData.ThreadHandle)
            CloseHandle((HANDLE)(ULONG_PTR)ProcessData.ThreadHandle);
    }

Done:
    if (Disabled)
        EnableWindow(Root, TRUE);
    if (Desktop && Desktop != StartupInfo->lpDesktop)
        LocalFree(Desktop);
    if (Binding)
        RpcBindingFree(&Binding);
    if (Reason)
        *Reason = ElevationReason;

    return Error;
}

/* kernel32 */
DWORD
WINAPI
CheckElevationEnabled(
    _Out_ PBOOL Enabled);

BOOL
WINAPI
SHELL_IsElevationEnabled(VOID)
{
    BOOL Enabled = FALSE;

    return CheckElevationEnabled(&Enabled) == ERROR_SUCCESS && Enabled;
}

/**
 * @brief Starts a command line through AppInfo, finding the image the way CreateProcess would.
 *
 * @param[in] Force
 * TRUE for the runas verb, which elevates even images that run as invoker.
 */
DWORD
WINAPI
SHELL_RunElevated(
    _In_opt_ HWND Window,
    _In_ PWSTR CommandLine,
    _In_ DWORD CreationFlags,
    _In_opt_ PCWSTR Directory,
    _In_ LPSTARTUPINFOW StartupInfo,
    _Out_ LPPROCESS_INFORMATION ProcessInfo,
    _In_ BOOL Force)
{
    WCHAR Image[MAX_PATH];
    WCHAR FullPath[MAX_PATH];
    PCWSTR Source = CommandLine;
    PCWSTR End;
    SIZE_T Length;

    while (*Source == L' ' || *Source == L'\t')
        Source++;

    if (*Source == L'"')
    {
        Source++;
        End = wcschr(Source, L'"');
        if (!End)
            End = Source + wcslen(Source);
    }
    else
    {
        End = Source;
        while (*End && *End != L' ' && *End != L'\t')
            End++;
    }

    Length = End - Source;
    if (Length == 0 || Length >= ARRAYSIZE(Image))
        return ERROR_INVALID_PARAMETER;

    RtlCopyMemory(Image, Source, Length * sizeof(WCHAR));
    Image[Length] = UNICODE_NULL;

    if (!SearchPathW(NULL, Image, L".exe", ARRAYSIZE(FullPath), FullPath, NULL))
        return GetLastError();

    return SHELL_AicLaunchAdminProcess(FullPath,
                                       CommandLine,
                                       Force ? 1 : 0,
                                       CreationFlags,
                                       Directory,
                                       Window,
                                       StartupInfo,
                                       ProcessInfo,
                                       NULL);
}
