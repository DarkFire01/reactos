/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for per-service SIDs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

#include "svchlp.h"

/* Exit codes the service reports its token check with */
#define SID_CHECK_PASSED        0
#define SID_CHECK_NOT_FOUND     1
#define SID_CHECK_NOT_ENABLED   2
#define SID_CHECK_FAILED        3

static const WCHAR TestServiceName[] = L"RosServiceSidTest";

static SERVICE_STATUS_HANDLE StatusHandle;


static
PSID
CreateServiceSid(
    _In_ PCWSTR ServiceName)
{
    UNICODE_STRING Name;
    ULONG Length = 0;
    NTSTATUS Status;
    PSID Sid;

    RtlInitUnicodeString(&Name, ServiceName);

    Status = RtlCreateServiceSid(&Name, NULL, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return NULL;

    Sid = HeapAlloc(GetProcessHeap(), 0, Length);
    if (Sid == NULL)
        return NULL;

    Status = RtlCreateServiceSid(&Name, Sid, &Length);
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Sid);
        return NULL;
    }

    return Sid;
}


/**
 * @brief
 * Looks for the service SID in the process token and tells whether it is enabled.
 */
static
DWORD
CheckTokenForServiceSid(
    _In_ PCWSTR ServiceName)
{
    PTOKEN_GROUPS Groups = NULL;
    HANDLE Token = NULL;
    PSID ServiceSid;
    DWORD Length = 0;
    DWORD Result = SID_CHECK_FAILED;
    DWORD i;

    ServiceSid = CreateServiceSid(ServiceName);
    if (ServiceSid == NULL)
        return SID_CHECK_FAILED;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        goto done;

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Length);
    Groups = HeapAlloc(GetProcessHeap(), 0, Length);
    if (Groups == NULL)
        goto done;

    if (!GetTokenInformation(Token, TokenGroups, Groups, Length, &Length))
        goto done;

    Result = SID_CHECK_NOT_FOUND;
    for (i = 0; i < Groups->GroupCount; i++)
    {
        if (EqualSid(Groups->Groups[i].Sid, ServiceSid))
        {
            Result = (Groups->Groups[i].Attributes & SE_GROUP_ENABLED) ? SID_CHECK_PASSED
                                                                      : SID_CHECK_NOT_ENABLED;
            break;
        }
    }

done:
    if (Groups != NULL)
        HeapFree(GetProcessHeap(), 0, Groups);

    if (Token != NULL)
        CloseHandle(Token);

    HeapFree(GetProcessHeap(), 0, ServiceSid);
    return Result;
}


/*** Service part of the test ***/

static
VOID
ReportStatus(
    _In_ DWORD CurrentState,
    _In_ DWORD ExitCode)
{
    SERVICE_STATUS Status;

    ZeroMemory(&Status, sizeof(Status));
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = CurrentState;
    Status.dwWin32ExitCode = (ExitCode != 0) ? ERROR_SERVICE_SPECIFIC_ERROR : NO_ERROR;
    Status.dwServiceSpecificExitCode = ExitCode;

    SetServiceStatus(StatusHandle, &Status);
}


static
DWORD
WINAPI
ServiceHandler(
    _In_ DWORD Control,
    _In_ DWORD EventType,
    _In_ PVOID EventData,
    _In_ PVOID Context)
{
    return (Control == SERVICE_CONTROL_INTERROGATE) ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}


/* The pipe of svchlp is not open to service accounts, so the result travels in the exit code */
static
VOID
WINAPI
ServiceMain(
    _In_ DWORD Argc,
    _In_ PWSTR *Argv)
{
    StatusHandle = RegisterServiceCtrlHandlerExW(Argv[0], ServiceHandler, NULL);
    if (StatusHandle == NULL)
        return;

    ReportStatus(SERVICE_RUNNING, 0);
    ReportStatus(SERVICE_STOPPED, CheckTokenForServiceSid(Argv[0]));
}


static
VOID
RunService(
    _In_ PCSTR ServiceNameA)
{
    WCHAR ServiceNameW[MAX_PATH];
    SERVICE_TABLE_ENTRYW Table[] =
    {
        { ServiceNameW, ServiceMain },
        { NULL, NULL }
    };

    MultiByteToWideChar(CP_ACP, 0, ServiceNameA, -1, ServiceNameW, ARRAYSIZE(ServiceNameW));
    StartServiceCtrlDispatcherW(Table);
}


/*** Tester part of the test ***/

static
DWORD
QuerySidType(
    _In_ SC_HANDLE Service)
{
    SERVICE_SID_INFO Info;
    DWORD Needed = 0;

    Info.dwServiceSidType = 0xDEADBEEF;
    if (!QueryServiceConfig2W(Service, SERVICE_CONFIG_SERVICE_SID_INFO, (LPBYTE)&Info, sizeof(Info), &Needed))
        return 0xDEADBEEF;

    return Info.dwServiceSidType;
}


static
VOID
TestConfig(
    _In_ SC_HANDLE Service)
{
    SERVICE_SID_INFO Info;
    DWORD Needed;
    DWORD Value;
    DWORD Size;
    HKEY Key;
    BOOL Ret;

    /* A NULL buffer reports the size */
    Needed = 0;
    SetLastError(0xDEADBEEF);
    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_SERVICE_SID_INFO, NULL, 0, &Needed);
    ok(!Ret, "QueryServiceConfig2W succeeded\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Error %lu\n", GetLastError());
    ok(Needed == sizeof(SERVICE_SID_INFO), "Needed %lu\n", Needed);

    Needed = 0;
    SetLastError(0xDEADBEEF);
    Ret = QueryServiceConfig2A(Service, SERVICE_CONFIG_SERVICE_SID_INFO, NULL, 0, &Needed);
    ok(!Ret, "QueryServiceConfig2A succeeded\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Error %lu\n", GetLastError());
    ok(Needed == sizeof(SERVICE_SID_INFO), "Needed %lu\n", Needed);

    /* New services have no SID */
    ok(QuerySidType(Service) == SERVICE_SID_TYPE_NONE, "SID type %lu\n", QuerySidType(Service));

    Info.dwServiceSidType = SERVICE_SID_TYPE_RESTRICTED;
    Ret = ChangeServiceConfig2W(Service, SERVICE_CONFIG_SERVICE_SID_INFO, &Info);
    ok(Ret, "ChangeServiceConfig2W failed: %lu\n", GetLastError());
    ok(QuerySidType(Service) == SERVICE_SID_TYPE_RESTRICTED, "SID type %lu\n", QuerySidType(Service));

    /* Only none, unrestricted and restricted are valid */
    Info.dwServiceSidType = 2;
    SetLastError(0xDEADBEEF);
    Ret = ChangeServiceConfig2W(Service, SERVICE_CONFIG_SERVICE_SID_INFO, &Info);
    ok(!Ret, "ChangeServiceConfig2W succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "Error %lu\n", GetLastError());
    ok(QuerySidType(Service) == SERVICE_SID_TYPE_RESTRICTED, "SID type %lu\n", QuerySidType(Service));

    Info.dwServiceSidType = SERVICE_SID_TYPE_UNRESTRICTED;
    Ret = ChangeServiceConfig2A(Service, SERVICE_CONFIG_SERVICE_SID_INFO, &Info);
    ok(Ret, "ChangeServiceConfig2A failed: %lu\n", GetLastError());
    ok(QuerySidType(Service) == SERVICE_SID_TYPE_UNRESTRICTED, "SID type %lu\n", QuerySidType(Service));

    /* The type lands in the service key */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Services\\RosServiceSidTest",
                      0,
                      KEY_QUERY_VALUE,
                      &Key) == ERROR_SUCCESS)
    {
        Value = 0;
        Size = sizeof(Value);
        ok(RegQueryValueExW(Key, L"ServiceSidType", NULL, NULL, (LPBYTE)&Value, &Size) == ERROR_SUCCESS,
           "ServiceSidType missing\n");
        ok(Value == SERVICE_SID_TYPE_UNRESTRICTED, "ServiceSidType %lu\n", Value);
        RegCloseKey(Key);
    }
    else
    {
        skip("Service key not found\n");
    }
}


typedef DWORD (WINAPI *PFN_I_SC_REPARSE_SERVICE_DATABASE)(DWORD);
typedef DWORD (WINAPI *PFN_REPARSE_SERVICE_CONFIG)(SC_HANDLE, LPCWSTR, LPCWSTR);


static
VOID
TestPrivileges(
    _In_ SC_HANDLE Service)
{
    static WCHAR Privileges[] = L"SeChangeNotifyPrivilege\0SeImpersonatePrivilege\0";
    static WCHAR BadPrivileges[] = L"SeNoSuchPrivilege\0";
    static WCHAR NoPrivileges[] = L"\0";
    static CHAR PrivilegesA[] = "SeChangeNotifyPrivilege\0";
    SERVICE_REQUIRED_PRIVILEGES_INFOW InfoW;
    SERVICE_REQUIRED_PRIVILEGES_INFOA InfoA;
    LPSERVICE_REQUIRED_PRIVILEGES_INFOW pInfoW;
    LPSERVICE_REQUIRED_PRIVILEGES_INFOA pInfoA;
    ULONG_PTR Buffer[128];
    DWORD Needed;
    BOOL Ret;

    pInfoW = (LPSERVICE_REQUIRED_PRIVILEGES_INFOW)Buffer;
    pInfoA = (LPSERVICE_REQUIRED_PRIVILEGES_INFOA)Buffer;

    /* Without the value only the structure is returned */
    Needed = 0;
    SetLastError(0xDEADBEEF);
    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, NULL, 0, &Needed);
    ok(!Ret, "QueryServiceConfig2W succeeded\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Error %lu\n", GetLastError());
    ok(Needed == sizeof(InfoW), "Needed %lu\n", Needed);

    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (LPBYTE)Buffer, sizeof(Buffer), &Needed);
    ok(Ret, "QueryServiceConfig2W failed: %lu\n", GetLastError());
    if (Ret)
        ok(pInfoW->pmszRequiredPrivileges == NULL, "List %p\n", pInfoW->pmszRequiredPrivileges);

    InfoW.pmszRequiredPrivileges = Privileges;
    Ret = ChangeServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &InfoW);
    ok(Ret, "ChangeServiceConfig2W failed: %lu\n", GetLastError());

    Needed = 0;
    SetLastError(0xDEADBEEF);
    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, NULL, 0, &Needed);
    ok(!Ret, "QueryServiceConfig2W succeeded\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Error %lu\n", GetLastError());
    ok(Needed >= sizeof(InfoW) + sizeof(Privileges), "Needed %lu\n", Needed);

    ZeroMemory(Buffer, sizeof(Buffer));
    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (LPBYTE)Buffer, sizeof(Buffer), &Needed);
    ok(Ret, "QueryServiceConfig2W failed: %lu\n", GetLastError());
    if (Ret && pInfoW->pmszRequiredPrivileges != NULL)
    {
        ok(memcmp(pInfoW->pmszRequiredPrivileges, Privileges, sizeof(Privileges)) == 0,
           "List %S\n", pInfoW->pmszRequiredPrivileges);
    }
    else
    {
        ok(FALSE, "No list returned\n");
    }

    ZeroMemory(Buffer, sizeof(Buffer));
    Ret = QueryServiceConfig2A(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (LPBYTE)Buffer, sizeof(Buffer), &Needed);
    ok(Ret, "QueryServiceConfig2A failed: %lu\n", GetLastError());
    if (Ret && pInfoA->pmszRequiredPrivileges != NULL)
    {
        ok(!strcmp(pInfoA->pmszRequiredPrivileges, "SeChangeNotifyPrivilege"),
           "First %s\n", pInfoA->pmszRequiredPrivileges);
        ok(!strcmp(pInfoA->pmszRequiredPrivileges + strlen(pInfoA->pmszRequiredPrivileges) + 1, "SeImpersonatePrivilege"),
           "Second %s\n", pInfoA->pmszRequiredPrivileges + strlen(pInfoA->pmszRequiredPrivileges) + 1);
    }
    else
    {
        ok(FALSE, "No list returned\n");
    }

    /* Unknown names are refused and leave the value alone */
    InfoW.pmszRequiredPrivileges = BadPrivileges;
    SetLastError(0xDEADBEEF);
    Ret = ChangeServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &InfoW);
    ok(!Ret, "ChangeServiceConfig2W succeeded\n");
    ok(GetLastError() == ERROR_NO_SUCH_PRIVILEGE, "Error %lu\n", GetLastError());

    InfoA.pmszRequiredPrivileges = PrivilegesA;
    Ret = ChangeServiceConfig2A(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &InfoA);
    ok(Ret, "ChangeServiceConfig2A failed: %lu\n", GetLastError());

    ZeroMemory(Buffer, sizeof(Buffer));
    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (LPBYTE)Buffer, sizeof(Buffer), &Needed);
    ok(Ret, "QueryServiceConfig2W failed: %lu\n", GetLastError());
    if (Ret && pInfoW->pmszRequiredPrivileges != NULL)
    {
        ok(!wcscmp(pInfoW->pmszRequiredPrivileges, L"SeChangeNotifyPrivilege"), "First %S\n", pInfoW->pmszRequiredPrivileges);
        ok(pInfoW->pmszRequiredPrivileges[wcslen(pInfoW->pmszRequiredPrivileges) + 1] == UNICODE_NULL, "More than one\n");
    }

    /* An empty list removes the value */
    InfoW.pmszRequiredPrivileges = NoPrivileges;
    Ret = ChangeServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &InfoW);
    ok(Ret, "ChangeServiceConfig2W failed: %lu\n", GetLastError());

    Ret = QueryServiceConfig2W(Service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (LPBYTE)Buffer, sizeof(Buffer), &Needed);
    ok(Ret, "QueryServiceConfig2W failed: %lu\n", GetLastError());
    if (Ret)
        ok(pInfoW->pmszRequiredPrivileges == NULL, "List %p\n", pInfoW->pmszRequiredPrivileges);
}


static
VOID
TestReparse(
    _In_ SC_HANDLE Manager)
{
    PFN_I_SC_REPARSE_SERVICE_DATABASE pReparseDatabase;
    PFN_REPARSE_SERVICE_CONFIG pReparseConfig;
    HMODULE Module;

    Module = GetModuleHandleW(L"advapi32.dll");
    pReparseDatabase = (PFN_I_SC_REPARSE_SERVICE_DATABASE)GetProcAddress(Module, "I_ScReparseServiceDatabase");
    if (pReparseDatabase == NULL)
    {
        skip("I_ScReparseServiceDatabase not found\n");
    }
    else
    {
        /* Only TransactedServices and TransactedServices01 exist */
        ok(pReparseDatabase(2) == ERROR_INVALID_PARAMETER, "Index 2 accepted\n");
    }

    pReparseConfig = (PFN_REPARSE_SERVICE_CONFIG)GetProcAddress(Module, "ReparseServiceConfig");
    if (pReparseConfig == NULL)
    {
        Module = LoadLibraryW(L"sechost.dll");
        if (Module != NULL)
            pReparseConfig = (PFN_REPARSE_SERVICE_CONFIG)GetProcAddress(Module, "ReparseServiceConfig");
    }

    if (pReparseConfig == NULL)
    {
        skip("ReparseServiceConfig not found\n");
        return;
    }

    ok(pReparseConfig(NULL, L"SYSTEM", TestServiceName) == ERROR_INVALID_PARAMETER, "NULL handle accepted\n");
    ok(pReparseConfig(Manager, NULL, TestServiceName) == ERROR_INVALID_PARAMETER, "NULL root accepted\n");
    ok(pReparseConfig(Manager, L"SYSTEM", NULL) == ERROR_INVALID_PARAMETER, "NULL name accepted\n");
}


static
VOID
TestSidName(VOID)
{
    WCHAR Name[MAX_PATH];
    WCHAR Domain[MAX_PATH];
    DWORD NameLength = ARRAYSIZE(Name);
    DWORD DomainLength = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    PSID Sid;
    BOOL Ret;

    Sid = CreateServiceSid(TestServiceName);
    if (Sid == NULL)
    {
        skip("RtlCreateServiceSid failed\n");
        return;
    }

    Ret = LookupAccountSidW(NULL, Sid, Name, &NameLength, Domain, &DomainLength, &Use);
    ok(Ret, "LookupAccountSidW failed: %lu\n", GetLastError());
    if (Ret)
    {
        ok(_wcsicmp(Domain, L"NT SERVICE") == 0, "Domain %S\n", Domain);
        ok(_wcsicmp(Name, TestServiceName) == 0, "Name %S\n", Name);
    }

    HeapFree(GetProcessHeap(), 0, Sid);
}


static
VOID
TestToken(
    _In_ SC_HANDLE Service)
{
    SERVICE_STATUS Status;
    DWORD Wait;

    if (!StartServiceW(Service, 0, NULL))
    {
        ok(FALSE, "StartServiceW failed: %lu\n", GetLastError());
        return;
    }

    for (Wait = 0; Wait < 100; Wait++)
    {
        ZeroMemory(&Status, sizeof(Status));
        if (!QueryServiceStatus(Service, &Status) || Status.dwCurrentState == SERVICE_STOPPED)
            break;
        Sleep(100);
    }

    ok(Status.dwCurrentState == SERVICE_STOPPED, "State %lu\n", Status.dwCurrentState);
    ok(Status.dwWin32ExitCode == NO_ERROR,
       "Token check failed: exit %lu, result %lu\n",
       Status.dwWin32ExitCode,
       Status.dwServiceSpecificExitCode);
}


START_TEST(ServiceSid)
{
    SC_HANDLE Manager;
    SC_HANDLE Service;
    int argc;
    char **argv;

    /* Started by the SCM as the test service */
    argc = winetest_get_mainargs(&argv);
    if (argc >= 3)
    {
        RunService(argv[2]);
        return;
    }

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (Manager == NULL)
    {
        skip("OpenSCManagerW failed: %lu\n", GetLastError());
        return;
    }

    Service = register_service_exW(Manager,
                                   L"ServiceSid",
                                   TestServiceName,
                                   NULL,
                                   SERVICE_ALL_ACCESS,
                                   SERVICE_WIN32_OWN_PROCESS,
                                   SERVICE_DEMAND_START,
                                   SERVICE_ERROR_IGNORE,
                                   NULL,
                                   NULL,
                                   NULL,
                                   L"NT AUTHORITY\\LocalService",
                                   L"");
    if (Service == NULL)
    {
        CloseServiceHandle(Manager);
        return;
    }

    TestConfig(Service);
    TestPrivileges(Service);
    TestSidName();
    TestToken(Service);
    TestReparse(Manager);

    ok(DeleteService(Service), "DeleteService failed: %lu\n", GetLastError());
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}
