/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/win32/lsasrv/service.c
 * PURPOSE:     Security service
 * COPYRIGHT:   Copyright 2016, 2019 Eric Kohl <eric.kohl@reactos.org>
 */

/* INCLUDES ****************************************************************/

#include "lsasrv.h"
#include <winsvc.h>
#include <winsvc_undoc.h>

typedef VOID (WINAPI *PNETLOGONMAIN)(INT ArgCount, PWSTR *ArgVector);

/* Stop block a hosted service DLL fills when it starts */
typedef VOID (NTAPI *PLSAP_HOSTED_STOP_ROUTINE)(PVOID Context);

typedef struct _LSAP_HOSTED_STOP_BLOCK
{
    PLSAP_HOSTED_STOP_ROUTINE Callback;
    HANDLE StopEvent;
    PVOID Context;
} LSAP_HOSTED_STOP_BLOCK, *PLSAP_HOSTED_STOP_BLOCK;

typedef HRESULT (WINAPI *PLSAP_HOSTED_SERVICE_MAIN)(DWORD ArgCount, PWSTR *ArgVector, PLSAP_HOSTED_STOP_BLOCK StopBlock);

/* A service whose DLL comes from its Parameters\ServiceDll value */
typedef struct _LSAP_HOSTED_SERVICE
{
    PCWSTR Name;
    PCSTR EntryPoint;
    CRITICAL_SECTION StartLock;
    HMODULE Module;
    HANDLE Wait;
    PLSAP_HOSTED_STOP_ROUTINE StopCallback;
    PVOID StopContext;
} LSAP_HOSTED_SERVICE, *PLSAP_HOSTED_SERVICE;

/* Network status codes a hosted service fails with are reported as service specific */
#define LSAP_NET_STATUS_FIRST   2100
#define LSAP_NET_STATUS_LAST    5899

static VOID WINAPI NetlogonServiceMain(DWORD dwArgc, PWSTR *pszArgv);
static VOID WINAPI SamSsServiceMain(DWORD dwArgc, PWSTR *pszArgv);
static VOID WINAPI KeyIsoHostServiceMain(DWORD dwArgc, PWSTR *pszArgv);

SERVICE_TABLE_ENTRYW ServiceTable[] =
{
    {L"NETLOGON", NetlogonServiceMain},
    {L"SAMSS", SamSsServiceMain},
    {L"KEYISO", KeyIsoHostServiceMain},
    {NULL, NULL}
};

static CRITICAL_SECTION LsapHostedServiceLock;
static LSAP_HOSTED_SERVICE LsapKeyIsoService = {L"KeyIso", "KeyIsoServiceMain"};


/* FUNCTIONS ***************************************************************/

static
VOID
WINAPI
NetlogonServiceMain(
    _In_ DWORD dwArgc,
    _In_ PWSTR *pszArgv)
{
    HINSTANCE hNetlogon = NULL;
    PNETLOGONMAIN pNetlogonMain = NULL;

    TRACE("NetlogonServiceMain(%lu %p)\n", dwArgc, pszArgv);

    hNetlogon = LoadLibraryW(L"Netlogon.dll");
    if (hNetlogon == NULL)
    {
        ERR("LoadLibrary() failed!\n");
        return;
    }

    pNetlogonMain = (PNETLOGONMAIN)GetProcAddress(hNetlogon, "NlNetlogonMain");
    if (pNetlogonMain == NULL)
    {
        ERR("GetProcAddress(NlNetlogonMain) failed!\n");
        FreeLibrary(hNetlogon);
        return;
    }

    TRACE("NlNetlogonMain %p\n", pNetlogonMain);

    pNetlogonMain(dwArgc, pszArgv);
}


static
VOID
WINAPI
SamSsControlHandler(
    _In_ DWORD fdwControl)
{
    TRACE("SamSsControlHandler(%lu)\n", fdwControl);
}


static
VOID
WINAPI
SamSsServiceMain(
    _In_ DWORD dwArgc,
    _In_ PWSTR *pszArgv)
{
    SERVICE_STATUS_HANDLE hStatus;
    SERVICE_STATUS ServiceStatus;

    TRACE("SamSsServiceMain(%lu %p)\n", dwArgc, pszArgv);

    hStatus = RegisterServiceCtrlHandlerW(L"SAMSS",
                                          SamSsControlHandler);
    if (hStatus == NULL)
        return;

    ServiceStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    ServiceStatus.dwCurrentState = SERVICE_START_PENDING;
    ServiceStatus.dwControlsAccepted = 0;
    ServiceStatus.dwWin32ExitCode = ERROR_SUCCESS;
    ServiceStatus.dwServiceSpecificExitCode = ERROR_SUCCESS;
    ServiceStatus.dwCheckPoint = 1;
    ServiceStatus.dwWaitHint = 0x7530;

    SetServiceStatus(hStatus, &ServiceStatus);

    ServiceStatus.dwCurrentState = SERVICE_RUNNING;
    ServiceStatus.dwCheckPoint = 0;
    ServiceStatus.dwWaitHint = 0;

    SetServiceStatus(hStatus, &ServiceStatus);
}


static
VOID
WINAPI
LsapHostedServiceControl(
    _In_ DWORD fdwControl)
{
    TRACE("LsapHostedServiceControl(%lu)\n", fdwControl);
}


/**
 * @brief Reads the ServiceDll value of a hosted service and expands it.
 */
static
NTSTATUS
LsapGetServiceDll(
    _In_ PCWSTR ServiceName,
    _Out_writes_(BufferChars) PWSTR Buffer,
    _In_ DWORD BufferChars)
{
    WCHAR KeyPath[MAX_PATH];
    WCHAR Expanded[MAX_PATH];
    HKEY hKey;
    DWORD Type;
    DWORD Size;
    DWORD Chars;
    LONG Error;

    _snwprintf(KeyPath, ARRAYSIZE(KeyPath) - 1, L"System\\CurrentControlSet\\Services\\%s\\Parameters", ServiceName);
    KeyPath[ARRAYSIZE(KeyPath) - 1] = UNICODE_NULL;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, MAXIMUM_ALLOWED, &hKey);
    if (Error != ERROR_SUCCESS)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    ZeroMemory(Buffer, BufferChars * sizeof(WCHAR));
    Size = (BufferChars - 1) * sizeof(WCHAR);
    Error = RegQueryValueExW(hKey, L"ServiceDll", NULL, &Type, (PBYTE)Buffer, &Size);
    RegCloseKey(hKey);

    if (Error == ERROR_MORE_DATA)
        return STATUS_BUFFER_TOO_SMALL;
    if (Error == ERROR_FILE_NOT_FOUND)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    if (Error != ERROR_SUCCESS)
        return STATUS_UNSUCCESSFUL;
    if (Type != REG_SZ && Type != REG_EXPAND_SZ && Type != REG_MULTI_SZ)
        return STATUS_UNSUCCESSFUL;

    if (Type == REG_EXPAND_SZ)
    {
        Chars = ExpandEnvironmentStringsW(Buffer, Expanded, ARRAYSIZE(Expanded));
        if (!Chars)
            return STATUS_UNSUCCESSFUL;
        if (Chars > BufferChars || Chars > ARRAYSIZE(Expanded))
            return STATUS_BUFFER_TOO_SMALL;
        CopyMemory(Buffer, Expanded, Chars * sizeof(WCHAR));
    }

    return STATUS_SUCCESS;
}


/**
 * @brief Runs on the thread pool once a hosted service signals its stop event.
 */
static
VOID
CALLBACK
LsapHostedServiceStopped(
    _In_ PVOID Parameter,
    _In_ BOOLEAN TimedOut)
{
    PLSAP_HOSTED_SERVICE Service = Parameter;
    PLSAP_HOSTED_STOP_ROUTINE Callback;
    PVOID Context;
    HMODULE Module;
    HANDLE Wait;

    UNREFERENCED_PARAMETER(TimedOut);

    if (!Service)
        return;

    EnterCriticalSection(&LsapHostedServiceLock);
    Callback = Service->StopCallback;
    Context = Service->StopContext;
    Module = Service->Module;
    Wait = Service->Wait;
    if (Callback)
    {
        Service->StopCallback = NULL;
        Service->StopContext = NULL;
        Service->Module = NULL;
        Service->Wait = NULL;
    }
    LeaveCriticalSection(&LsapHostedServiceLock);

    if (!Callback)
        return;

    if (Wait && !UnregisterWaitEx(Wait, NULL) && GetLastError() != ERROR_IO_PENDING)
        ERR("UnregisterWaitEx failed for %S (%lu)\n", Service->Name, GetLastError());

    Callback(Context);
    FreeLibrary(Module);
}


/**
 * @brief Loads a hosted service DLL, starts it and waits for its stop event.
 * On failure the service is reported stopped.
 */
static
VOID
LsapStartHostedService(
    _In_ PLSAP_HOSTED_SERVICE Service,
    _In_ DWORD dwArgc,
    _In_ PWSTR *pszArgv)
{
    PLSAP_HOSTED_SERVICE_MAIN ServiceMain;
    LSAP_HOSTED_STOP_BLOCK StopBlock;
    SERVICE_STATUS_HANDLE hStatus;
    SERVICE_STATUS ServiceStatus;
    WCHAR DllPath[MAX_PATH];
    HMODULE Module = NULL;
    HANDLE Wait = NULL;
    DWORD dwError = ERROR_SUCCESS;
    NTSTATUS Status;
    HRESULT Result;

    ZeroMemory(&StopBlock, sizeof(StopBlock));

    EnterCriticalSection(&Service->StartLock);

    Status = LsapGetServiceDll(Service->Name, DllPath, ARRAYSIZE(DllPath));
    if (!NT_SUCCESS(Status))
    {
        ERR("No ServiceDll for %S (Status 0x%08lx)\n", Service->Name, Status);
        goto Failed;
    }

    Module = LoadLibraryExW(DllPath, NULL, 0);
    if (!Module)
    {
        dwError = GetLastError();
        ERR("Failed to load %S (%lu)\n", DllPath, dwError);
        goto Failed;
    }

    ServiceMain = (PLSAP_HOSTED_SERVICE_MAIN)GetProcAddress(Module, Service->EntryPoint);
    if (!ServiceMain)
    {
        dwError = GetLastError();
        goto Failed;
    }

    Result = ServiceMain(dwArgc, pszArgv, &StopBlock);
    if (FAILED(Result))
    {
        ERR("%S failed to start (0x%08lx)\n", Service->Name, Result);
        goto Failed;
    }

    if (!RegisterWaitForSingleObject(&Wait,
                                     StopBlock.StopEvent,
                                     LsapHostedServiceStopped,
                                     Service,
                                     INFINITE,
                                     WT_EXECUTEONLYONCE | WT_EXECUTELONGFUNCTION))
    {
        dwError = GetLastError();
        goto Failed;
    }

    EnterCriticalSection(&LsapHostedServiceLock);
    Service->StopCallback = StopBlock.Callback;
    Service->StopContext = StopBlock.Context;
    Service->Module = Module;
    Service->Wait = Wait;
    LeaveCriticalSection(&LsapHostedServiceLock);

    LeaveCriticalSection(&Service->StartLock);
    return;

Failed:
    if (Module)
        FreeLibrary(Module);

    hStatus = RegisterServiceCtrlHandlerW(Service->Name, LsapHostedServiceControl);
    if (hStatus)
    {
        ServiceStatus.dwServiceType = SERVICE_WIN32;
        ServiceStatus.dwCurrentState = SERVICE_STOPPED;
        ServiceStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PAUSE_CONTINUE;
        ServiceStatus.dwWin32ExitCode = dwError;
        ServiceStatus.dwServiceSpecificExitCode = dwError;
        ServiceStatus.dwCheckPoint = 0;
        ServiceStatus.dwWaitHint = 0;

        if (dwError >= LSAP_NET_STATUS_FIRST && dwError <= LSAP_NET_STATUS_LAST)
            ServiceStatus.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;

        SetServiceStatus(hStatus, &ServiceStatus);
    }

    LeaveCriticalSection(&Service->StartLock);
}


static
VOID
WINAPI
KeyIsoHostServiceMain(
    _In_ DWORD dwArgc,
    _In_ PWSTR *pszArgv)
{
    TRACE("KeyIsoHostServiceMain(%lu %p)\n", dwArgc, pszArgv);

    LsapStartHostedService(&LsapKeyIsoService, dwArgc, pszArgv);
}


/**
 * @brief Publishes the LSA process id in Control\Lsa\LsaPid.
 */
static
VOID
LsapPublishProcessId(VOID)
{
    DWORD ProcessId = GetCurrentProcessId();
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"System\\CurrentControlSet\\Control\\Lsa",
                      0,
                      KEY_READ | KEY_WRITE,
                      &hKey) != ERROR_SUCCESS)
    {
        ERR("Failed to open the Lsa key\n");
        return;
    }

    if (RegSetValueExW(hKey, L"LsaPid", 0, REG_DWORD, (PBYTE)&ProcessId, sizeof(ProcessId)) != ERROR_SUCCESS)
        ERR("Failed to write LsaPid\n");

    RegCloseKey(hKey);
}


static
DWORD
WINAPI
DispatcherThread(
    _In_ PVOID pParameter)
{
    HANDLE hEvent;
    DWORD dwError;

    TRACE("DispatcherThread(%p)\n", pParameter);

    /* Create or open the SECURITY_SERVICES_STARTED event */
    hEvent = CreateEventW(NULL,
                          TRUE,
                          FALSE,
                          L"SECURITY_SERVICES_STARTED");
    if (hEvent == NULL)
    {
        dwError = GetLastError();
        if (dwError != ERROR_ALREADY_EXISTS)
            return dwError;

        hEvent = OpenEventW(SYNCHRONIZE,
                            FALSE,
                            L"SECURITY_SERVICES_STARTED");
        if (hEvent == NULL)
            return GetLastError();
    }

    /* Wait for the SECURITY_SERVICES_STARTED event to be signaled */
    TRACE("Waiting for the SECURITY_SERVICES_STARTED event!\n");
    dwError = WaitForSingleObject(hEvent, INFINITE);
    TRACE("WaitForSingleObject returned %lu\n", dwError);

    /* Close the event handle */
    CloseHandle(hEvent);

    /* Fail, if the event was not signaled */
    if (dwError != WAIT_OBJECT_0)
    {
        ERR("Wait failed!\n");
        return dwError;
    }

    /* This is the security process */
    I_ScIsSecurityProcess();

    /* Start the services */
    TRACE("Start the security services!\n");
    if (!StartServiceCtrlDispatcherW(ServiceTable))
        return GetLastError();

    TRACE("Done!\n");

    return ERROR_SUCCESS;
}


NTSTATUS
WINAPI
ServiceInit(VOID)
{
    HANDLE hThread;
    DWORD dwThreadId;

    TRACE("ServiceInit()\n");

    LsapPublishProcessId();

    InitializeCriticalSection(&LsapHostedServiceLock);
    InitializeCriticalSection(&LsapKeyIsoService.StartLock);

    hThread = CreateThread(NULL,
                           0,
                           DispatcherThread,
                           NULL,
                           0,
                           &dwThreadId);
    if (hThread == NULL)
       return (NTSTATUS)GetLastError();

    return STATUS_SUCCESS;
}

/* EOF */
