/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User mode driver framework driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "wudfdmp.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static const WCHAR WudfKeyPath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF";

WudfDriverManager *g_DriverManager = NULL;

static HMODULE g_PlatformModule = NULL;
static PFN_WUDFDM_SHUTDOWN_PLATFORM g_ShutdownPlatform = NULL;
static IUMDFPlatform *g_Platform = NULL;
static IUMDFPlatform *g_PlatformCore = NULL;
IUMDFPlatformSecurity *g_PlatformSecurity = NULL;
static IUMDFPlatformSecurity *g_CoreSecurity = NULL;
static WCHAR g_RootPath[MAX_PATH];

DM_DEVICE_API g_DevApi;

/* FUNCTIONS ****************************************************************/

PVOID
DmHeapObject::operator new(
    _In_ size_t Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
DmHeapObject::operator delete(
    _In_opt_ PVOID Memory)
{
    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

PWSTR
DmAllocateString(
    _In_ SIZE_T Cch)
{
    return (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Cch * sizeof(WCHAR));
}

VOID
DmFreeString(
    _In_opt_ PWSTR String)
{
    if (String != NULL)
        HeapFree(GetProcessHeap(), 0, String);
}

PWSTR
DmDuplicateString(
    _In_ PCWSTR Source)
{
    SIZE_T Cch = wcslen(Source) + 1;
    PWSTR Copy;

    Copy = DmAllocateString(Cch);
    if (Copy != NULL)
        RtlCopyMemory(Copy, Source, Cch * sizeof(WCHAR));

    return Copy;
}

/**
 * @brief Reads a DWORD value, returning FALSE when it is missing or not a DWORD.
 */
BOOLEAN
DmQueryDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ PULONG Value)
{
    DWORD Type = 0;
    DWORD Size = sizeof(*Value);
    ULONG Data = 0;

    if (RegQueryValueExW(Key, Name, NULL, &Type, (LPBYTE)&Data, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
    {
        return FALSE;
    }

    *Value = Data;
    return TRUE;
}

/**
 * @brief Reads a string value and expands REG_EXPAND_SZ data. The caller frees the result.
 */
PWSTR
DmQueryString(
    _In_ HKEY Key,
    _In_ PCWSTR Name)
{
    DWORD Type = 0;
    DWORD Size = 0;
    DWORD Cch;
    PWSTR Raw;
    PWSTR Expanded;

    if (RegQueryValueExW(Key, Name, NULL, &Type, NULL, &Size) != ERROR_SUCCESS)
        return NULL;

    if (Type != REG_SZ && Type != REG_EXPAND_SZ && Type != REG_MULTI_SZ)
        return NULL;

    Raw = DmAllocateString(Size / sizeof(WCHAR) + 1);
    if (Raw == NULL)
        return NULL;

    if (RegQueryValueExW(Key, Name, NULL, &Type, (LPBYTE)Raw, &Size) != ERROR_SUCCESS)
    {
        DmFreeString(Raw);
        return NULL;
    }
    Raw[Size / sizeof(WCHAR)] = UNICODE_NULL;

    if (Type != REG_EXPAND_SZ)
        return Raw;

    Cch = ExpandEnvironmentStringsW(Raw, NULL, 0);
    Expanded = (Cch != 0) ? DmAllocateString(Cch) : NULL;
    if (Expanded != NULL && ExpandEnvironmentStringsW(Raw, Expanded, Cch) == 0)
    {
        DmFreeString(Expanded);
        Expanded = NULL;
    }

    DmFreeString(Raw);
    return Expanded;
}

/**
 * @brief Accepts only the braced 38 character form of a GUID.
 */
BOOLEAN
DmIsGuidString(
    _In_ PCWSTR String)
{
    WCHAR Inner[37];
    UUID Uuid;

    if (wcslen(String) != 38 || String[0] != L'{' || String[37] != L'}')
        return FALSE;

    RtlCopyMemory(Inner, &String[1], 36 * sizeof(WCHAR));
    Inner[36] = UNICODE_NULL;

    return UuidFromStringW((RPC_WSTR)Inner, &Uuid) == RPC_S_OK;
}

static
BOOLEAN
DmIsRunningWinPE(VOID)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"System\\CurrentControlSet\\Control\\MiniNT",
                      0,
                      KEY_READ,
                      &Key) != ERROR_SUCCESS)
    {
        return FALSE;
    }

    RegCloseKey(Key);
    return TRUE;
}

static
BOOLEAN
DmIsEnabledInWinPE(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"UMDF-WINPE-ENABLED");
    ULONG Type = 0;
    ULONG Value = 0;
    ULONG Size = 0;

    if (!NT_SUCCESS(NtQueryLicenseValue(&Name, &Type, &Value, sizeof(Value), &Size)))
        return FALSE;

    return (Size == sizeof(Value) && Type == REG_DWORD && Value == 1);
}

/**
 * @brief Builds the platform root directory under ProgramData.
 *
 * kb services.exe may not have ProgramData in its environment, so the profile
 * list value is used when the variable does not expand.
 */
static
DWORD
DmBuildRootPath(VOID)
{
    DWORD Cch;
    HKEY Key;
    PWSTR Base;

    Cch = ExpandEnvironmentStringsW(L"%ProgramData%\\Microsoft\\WDF\\", g_RootPath, RTL_NUMBER_OF(g_RootPath));
    if (Cch == 0)
        return GetLastError();
    if (Cch > RTL_NUMBER_OF(g_RootPath))
        return ERROR_INVALID_DATA;
    if (g_RootPath[0] != L'%')
        return ERROR_SUCCESS;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                      0,
                      KEY_READ,
                      &Key) != ERROR_SUCCESS)
    {
        return ERROR_SUCCESS;
    }

    Base = DmQueryString(Key, L"ProgramData");
    RegCloseKey(Key);
    if (Base == NULL)
        return ERROR_SUCCESS;

    if (FAILED(StringCchPrintfW(g_RootPath, RTL_NUMBER_OF(g_RootPath), L"%s\\Microsoft\\WDF\\", Base)))
    {
        DmFreeString(Base);
        return ERROR_INVALID_DATA;
    }

    DmFreeString(Base);
    return ERROR_SUCCESS;
}

static
HRESULT
DmInitializePlatform(
    _In_ PFN_WUDFDM_GET_PLATFORM GetPlatform,
    _In_ PFN_WUDFDM_INIT_PLATFORM InitPlatform)
{
    HRESULT Result;
    DWORD Error;

    Error = DmBuildRootPath();
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Result = GetPlatform(WdfComponentDriverManager,
                         g_RootPath,
                         FALSE,
                         FALSE,
                         NULL,
                         NULL,
                         NULL,
                         NULL,
                         &g_Platform);
    if (FAILED(Result))
        return Result;

    Result = InitPlatform(g_Platform);
    if (FAILED(Result))
    {
        g_Platform->Release();
        g_Platform = NULL;
        return Result;
    }

    g_PlatformCore = g_Platform;
    g_PlatformCore->AddRef();
    g_PlatformCore->GetPlatformSecurity(&g_CoreSecurity);

    return g_Platform->GetPlatformSecurity(&g_PlatformSecurity);
}

static
VOID
DmShutdownPlatform(VOID)
{
    if (g_PlatformSecurity != NULL)
    {
        g_PlatformSecurity->Release();
        g_PlatformSecurity = NULL;
    }

    g_ShutdownPlatform();

    if (g_CoreSecurity != NULL)
    {
        g_CoreSecurity->Release();
        g_CoreSecurity = NULL;
    }

    if (g_PlatformCore != NULL)
    {
        g_PlatformCore->Release();
        g_PlatformCore = NULL;
    }

    g_Platform->Release();
    g_Platform = NULL;
}

WudfDriverManager::WudfDriverManager(VOID)
{
    m_LockReady = FALSE;
    m_Deleting = FALSE;
    m_ReconfigureAllowed = FALSE;
    m_RestartInOwnProcessByDefault = TRUE;
    m_NumDeviceStacksMax = WUDFDM_MAX_DEVICE_STACKS;
    m_HostProcessSharedByDefault = WUDFDM_DEFAULT_HOST_SHARING;
    m_HostDefaultTimeoutSeconds = WUDFDM_DEFAULT_HOST_TIMEOUT_SECONDS;
    m_PoolRestartLimit = WUDFDM_DEFAULT_POOL_RESTART_LIMIT;
    m_DeviceRestartLimit = WUDFDM_DEFAULT_DEVICE_RESTART_LIMIT;
    m_MinRunTimeMs = WUDFDM_DEFAULT_MIN_RUN_TIME_SECONDS * 1000ULL;
    m_DefaultHostProcessGuid = NULL;
    m_ControlObjectNames[WudfServiceTypeDriver] = NULL;
    m_ControlObjectNames[WudfServiceTypeCompanion] = NULL;
    m_HostDirectory = NULL;
    m_StopEvent = NULL;
    m_LpcInterface = NULL;
    m_Notification = NULL;
    m_Pool = NULL;
    m_CleanupGroup = NULL;
    InitializeListHead(&m_DevNodes);
    InitializeListHead(&m_Processes);
    m_OpenProcessGate = NULL;
    m_DebugMode = 0;
    m_DebugModeBinaries = NULL;
    RtlZeroMemory(&m_DebugModeChecked, sizeof(m_DebugModeChecked));
    RtlZeroMemory(&m_DebugModeWritten, sizeof(m_DebugModeWritten));

    if (InitializeCriticalSectionAndSpinCount(&m_Lock, 0))
        m_LockReady = TRUE;
}

WudfDriverManager::~WudfDriverManager(VOID)
{
    ASSERT(m_Deleting);

    if (m_Notification != NULL)
    {
        delete m_Notification;
        m_Notification = NULL;
    }

    if (m_CleanupGroup != NULL)
        CloseThreadpoolCleanupGroup(m_CleanupGroup);

    if (m_Pool != NULL)
        CloseThreadpool(m_Pool);

    if (m_HostDirectory != NULL)
        NtClose(m_HostDirectory);

    DmFreeString(m_ControlObjectNames[WudfServiceTypeDriver]);
    DmFreeString(m_ControlObjectNames[WudfServiceTypeCompanion]);
    DmFreeString(m_DefaultHostProcessGuid);
    DmFreeString(m_DebugModeBinaries);

    if (m_OpenProcessGate != NULL)
        CloseHandle(m_OpenProcessGate);

    if (m_LpcInterface != NULL)
        m_LpcInterface->Release();

    if (m_StopEvent != NULL)
        CloseHandle(m_StopEvent);

    if (m_LockReady)
        DeleteCriticalSection(&m_Lock);
}

DWORD
WudfDriverManager::LoadRegistrySettings(VOID)
{
    HKEY Key;
    ULONG Value;
    DWORD Error = ERROR_SUCCESS;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, WudfKeyPath, 0, KEY_READ, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (DmQueryDword(Key, L"ReconfigureDrvMgrAllowed", &Value))
        m_ReconfigureAllowed = (Value != 0);

    if (!DmQueryDword(Key, L"NumDeviceStacksMax", &m_NumDeviceStacksMax))
        m_NumDeviceStacksMax = WUDFDM_MAX_DEVICE_STACKS;

    if (m_NumDeviceStacksMax > WUDFDM_MAX_DEVICE_STACKS)
    {
        DPRINT1("WUDF: NumDeviceStacksMax %lu is above %u\n", m_NumDeviceStacksMax, WUDFDM_MAX_DEVICE_STACKS);
        Error = ERROR_INVALID_PARAMETER;
        goto Exit;
    }

    if (!DmQueryDword(Key, L"AutoRestartPoolCountLimit", &m_PoolRestartLimit))
        m_PoolRestartLimit = WUDFDM_DEFAULT_POOL_RESTART_LIMIT;

    if (!DmQueryDword(Key, L"AutoRestartDeviceCountLimit", &m_DeviceRestartLimit))
        m_DeviceRestartLimit = WUDFDM_DEFAULT_DEVICE_RESTART_LIMIT;

    if (DmQueryDword(Key, L"AutoRestartDeviceMinRunTimeInSec", &Value))
        m_MinRunTimeMs = (ULONG)(Value * 1000);
    else
        m_MinRunTimeMs = WUDFDM_DEFAULT_MIN_RUN_TIME_SECONDS * 1000ULL;

    if (DmQueryDword(Key, L"AutoRestartDeviceInOwnProcessByDefault", &Value))
        m_RestartInOwnProcessByDefault = (Value != 0);
    else
        m_RestartInOwnProcessByDefault = TRUE;

    if (!DmQueryDword(Key, L"HostProcessSharedByDefault", &m_HostProcessSharedByDefault) ||
        m_HostProcessSharedByDefault > WUDFDM_DEFAULT_HOST_SHARING)
    {
        m_HostProcessSharedByDefault = WUDFDM_DEFAULT_HOST_SHARING;
    }

    if (!DmQueryDword(Key, L"HostDefaultTimeoutSeconds", &m_HostDefaultTimeoutSeconds))
        m_HostDefaultTimeoutSeconds = WUDFDM_DEFAULT_HOST_TIMEOUT_SECONDS;

    m_DefaultHostProcessGuid = DmQueryString(Key, L"DefaultHostProcessGUID");
    if (m_DefaultHostProcessGuid == NULL)
    {
        DPRINT1("WUDF: DefaultHostProcessGUID is missing\n");
        Error = ERROR_BAD_CONFIGURATION;
    }
    else if (!DmIsGuidString(m_DefaultHostProcessGuid))
    {
        DPRINT1("WUDF: DefaultHostProcessGUID '%S' is not a GUID\n", m_DefaultHostProcessGuid);
        Error = ERROR_INVALID_PARAMETER;
    }

Exit:
    RegCloseKey(Key);
    return Error;
}

DWORD
WudfDriverManager::Initialize(
    _In_opt_ PCWSTR PortName)
{
    PFN_WUDFDM_GET_LPC GetLpcInterface;
    NTSTATUS Status;
    DWORD Error;

    if (!m_LockReady)
        return ERROR_NOT_ENOUGH_MEMORY;

    Error = LoadRegistrySettings();
    if (Error != ERROR_SUCCESS)
        return Error;

    GetLpcInterface = (PFN_WUDFDM_GET_LPC)GetProcAddress(g_PlatformModule, "WdfGetLpcInterface");
    if (GetLpcInterface == NULL)
        return GetLastError();

    Status = GetLpcInterface(&m_LpcInterface);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    /* Host processes create their ports under \UMDFCommunicationPorts\WUDF */
    Status = m_LpcInterface->WdfCreateHostProcessLpcObjectDirectory(
        m_LpcInterface->WdfGetLpcPortBaseName(WdfComponentHost),
        &m_HostDirectory);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDF: Host port directory creation failed 0x%lx\n", Status);
        return RtlNtStatusToDosError(Status);
    }

    m_Pool = CreateThreadpool(NULL);
    if (m_Pool == NULL)
        return GetLastError();

    m_CleanupGroup = CreateThreadpoolCleanupGroup();
    if (m_CleanupGroup == NULL)
        return GetLastError();

    /* Work items run on the private pool and are drained through the cleanup group */
    RtlZeroMemory(&m_CallbackEnvironment, sizeof(m_CallbackEnvironment));
    m_CallbackEnvironment.Version = 3;
    m_CallbackEnvironment.Pool = m_Pool;
    m_CallbackEnvironment.CleanupGroup = m_CleanupGroup;
    m_CallbackEnvironment.CallbackPriority = TP_CALLBACK_PRIORITY_NORMAL;
    m_CallbackEnvironment.Size = sizeof(m_CallbackEnvironment);

    m_StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (m_StopEvent == NULL)
        return GetLastError();

    /* Only one OpenProcess runs at a time; a second one fails instead of waiting */
    m_OpenProcessGate = CreateEventW(NULL, FALSE, TRUE, NULL);
    if (m_OpenProcessGate == NULL)
        return GetLastError();

    /* Callbacks from the transport find the manager through the global */
    g_DriverManager = this;

    m_Notification = new DrvMgrNotification();
    if (m_Notification == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Status = m_Notification->Initialize(m_LpcInterface, PortName);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDF: ProcessManagement listener failed 0x%lx\n", Status);
        m_Notification->MarkForDelete();
        delete m_Notification;
        m_Notification = NULL;
        return RtlNtStatusToDosError(Status);
    }

    if (!PostDeferredInitialization())
        return ERROR_GEN_FAILURE;

    return ERROR_SUCCESS;
}

VOID
WudfDriverManager::MarkForDelete(VOID)
{
    m_Deleting = TRUE;

    if (m_StopEvent != NULL)
        SetEvent(m_StopEvent);

    if (m_CleanupGroup != NULL)
        CloseThreadpoolCleanupGroupMembers(m_CleanupGroup, TRUE, NULL);

    if (m_Notification != NULL)
        m_Notification->MarkForDelete();
}

BOOLEAN
WudfDriverManager::SetControlObject(
    _In_reads_(NameCch) PCWSTR Name,
    _In_ SIZE_T NameCch,
    _In_ WUDF_SERVICE_TYPE ServiceType)
{
    PWSTR Formatted = NULL;
    SIZE_T Cch;
    HRESULT Result;

    EnterCriticalSection(&m_Lock);

    if (ServiceType != WudfServiceTypeDriver && ServiceType != WudfServiceTypeCompanion)
    {
        Result = E_INVALIDARG;
        goto Exit;
    }

    DmFreeString(m_ControlObjectNames[ServiceType]);
    m_ControlObjectNames[ServiceType] = NULL;

    /* Room for the \\.\ prefix and the terminator */
    Cch = NameCch + 6;
    if (Cch < NameCch)
    {
        Result = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        goto Exit;
    }

    Formatted = DmAllocateString(Cch);
    if (Formatted == NULL)
    {
        Result = HRESULT_FROM_NT(STATUS_NO_MEMORY);
        goto Exit;
    }

    Result = StringCchPrintfW(Formatted, Cch, L"\\\\.\\%s", Name);
    if (SUCCEEDED(Result))
        m_ControlObjectNames[ServiceType] = Formatted;

Exit:
    LeaveCriticalSection(&m_Lock);

    if (FAILED(Result))
    {
        DmFreeString(Formatted);
        DPRINT1("WUDF: Control object name for service type %d rejected 0x%lx\n", ServiceType, Result);
        return FALSE;
    }

    DPRINT1("WUDF: Control object for service type %d is %S\n", ServiceType, Formatted);
    return TRUE;
}

BOOLEAN
WudfDriverManager::PostDeferredInitialization(VOID)
{
    if (!TrySubmitThreadpoolCallback(DeferredInitialization, this, &m_CallbackEnvironment))
    {
        DPRINT1("WUDF: Deferred start could not be queued (%lu)\n", GetLastError());
        return FALSE;
    }

    return TRUE;
}

VOID
CALLBACK
WudfDriverManager::DeferredInitialization(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context)
{
    WudfDriverManager *Manager = (WudfDriverManager *)Context;

    CallbackMayRunLong(Instance);

    if (Manager->WaitForPlugPlay())
        Manager->EnableFailedDevices(TRUE);
}

static
BOOL
CALLBACK
DmBindDeviceApiOnce(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID *Context)
{
    HMODULE SetupApi;

    UNREFERENCED_PARAMETER(InitOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    SetupApi = LoadLibraryW(L"setupapi.dll");
    if (SetupApi == NULL)
        return FALSE;

    g_DevApi.GetClassDevs = (PFN_DM_GET_CLASS_DEVS)GetProcAddress(SetupApi, "SetupDiGetClassDevsW");
    g_DevApi.EnumDeviceInfo = (PFN_DM_ENUM_DEVICE)GetProcAddress(SetupApi, "SetupDiEnumDeviceInfo");
    g_DevApi.OpenDevRegKey = (PFN_DM_OPEN_DEV_KEY)GetProcAddress(SetupApi, "SetupDiOpenDevRegKey");
    g_DevApi.DestroyDeviceInfoList = (PFN_DM_DESTROY_LIST)GetProcAddress(SetupApi, "SetupDiDestroyDeviceInfoList");
    g_DevApi.GetDeviceRegistryProperty =
        (PFN_DM_GET_PROPERTY)GetProcAddress(SetupApi, "SetupDiGetDeviceRegistryPropertyW");
    g_DevApi.GetDeviceInstanceId = (PFN_DM_GET_INSTANCE_ID)GetProcAddress(SetupApi, "SetupDiGetDeviceInstanceIdW");
    g_DevApi.GetDevNodeStatus = (PFN_DM_GET_STATUS)GetProcAddress(SetupApi, "CM_Get_DevNode_Status");
    g_DevApi.SetupDevNode = (PFN_DM_SETUP_DEVNODE)GetProcAddress(SetupApi, "CM_Setup_DevNode");
    g_DevApi.LocateDevNode = (PFN_DM_LOCATE_DEVNODE)GetProcAddress(SetupApi, "CM_Locate_DevNodeW");
    g_DevApi.WaitServicesAvailable = (PFN_DM_WAIT_PNP)GetProcAddress(SetupApi, "CMP_WaitServicesAvailable");

    return (g_DevApi.GetClassDevs != NULL && g_DevApi.EnumDeviceInfo != NULL &&
            g_DevApi.OpenDevRegKey != NULL && g_DevApi.DestroyDeviceInfoList != NULL &&
            g_DevApi.GetDeviceRegistryProperty != NULL && g_DevApi.GetDeviceInstanceId != NULL &&
            g_DevApi.GetDevNodeStatus != NULL && g_DevApi.SetupDevNode != NULL &&
            g_DevApi.LocateDevNode != NULL && g_DevApi.WaitServicesAvailable != NULL);
}

/**
 * @brief Binds the device installer entry points once; process management and deferred start both use them.
 */
BOOLEAN
DmBindDeviceApi(VOID)
{
    static INIT_ONCE BindOnce = INIT_ONCE_STATIC_INIT;

    return InitOnceExecuteOnce(&BindOnce, DmBindDeviceApiOnce, NULL, NULL) != FALSE;
}

/**
 * @brief kb only: binds the device installer and waits for the Plug and Play service.
 *
 * Windows reaches the device APIs without waiting; kb's are RPC to umpnpmgr,
 * which autostart may not have started yet.
 */
BOOLEAN
WudfDriverManager::WaitForPlugPlay(VOID)
{
    ULONG Seconds;

    if (!DmBindDeviceApi())
        return FALSE;

    for (Seconds = 0; Seconds < WUDFDM_PNP_WAIT_SECONDS; Seconds += 1)
    {
        if (g_DevApi.WaitServicesAvailable(NULL) == CR_SUCCESS)
            return TRUE;

        if (WaitForSingleObject(m_StopEvent, 1000) != WAIT_TIMEOUT)
            return FALSE;
    }

    DPRINT1("WUDF: Plug and Play service did not come up\n");
    return FALSE;
}

/**
 * @brief Restarts UMDF devices that failed before the driver manager listened.
 * @return The number of devices that could not be restarted.
 */
ULONG
WudfDriverManager::EnableFailedDevices(
    _In_ BOOLEAN KeepGoing)
{
    SP_DEVINFO_DATA Device;
    HDEVINFO List;
    HKEY ParametersKey;
    HKEY WudfKey;
    ULONG Status;
    ULONG Problem;
    ULONG Failed = 0;
    ULONG Changed = 0;
    ULONG Index;
    LONG Error;

    List = g_DevApi.GetClassDevs(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (List == INVALID_HANDLE_VALUE)
    {
        DPRINT1("WUDF: Device enumeration failed (%lu)\n", GetLastError());
        return 0;
    }

    Device.cbSize = sizeof(Device);
    for (Index = 0; !m_Deleting && g_DevApi.EnumDeviceInfo(List, Index, &Device); Index += 1)
    {
        if (g_DevApi.GetDevNodeStatus(&Status, &Problem, Device.DevInst, 0) != CR_SUCCESS)
            continue;

        /* Started devices and ones the user turned off stay as they are */
        if (!(Status & DN_HAS_PROBLEM) ||
            Problem == CM_PROB_DISABLED ||
            Problem == CM_PROB_NOT_CONFIGURED)
        {
            /* Devices that never started go to transient state tracking, which arrives with host launch */
            continue;
        }

        /* Only devnodes with a Device Parameters\WUDF key belong to UMDF */
        ParametersKey = g_DevApi.OpenDevRegKey(List, &Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (ParametersKey == INVALID_HANDLE_VALUE)
            continue;

        Error = RegOpenKeyExW(ParametersKey, L"WUDF", 0, KEY_READ, &WudfKey);
        RegCloseKey(ParametersKey);
        if (Error != ERROR_SUCCESS)
            continue;
        RegCloseKey(WudfKey);

        DPRINT("WUDF: Devnode 0x%lx status 0x%lx problem %lu\n", Device.DevInst, Status, Problem);

        if (g_DevApi.SetupDevNode(Device.DevInst, CM_SETUP_DEVNODE_READY) == CR_SUCCESS)
        {
            Changed += 1;
        }
        else
        {
            Failed += 1;
            if (!KeepGoing)
                break;
        }
    }

    g_DevApi.DestroyDeviceInfoList(List);

    DPRINT("WUDF: %lu devices restarted, %lu failed\n", Changed, Failed);
    return Failed;
}

DWORD
WINAPI
InitWudfDriverManager(VOID)
{
    PFN_WUDFDM_GET_PLATFORM GetPlatform;
    PFN_WUDFDM_INIT_PLATFORM InitPlatform;
    WudfDriverManager *Manager;
    HRESULT Result;
    DWORD Error;

    /* Only the session 0 service controller hosts the driver manager */
    if (NtCurrentPeb()->SessionId != 0)
        return ERROR_NOT_SUPPORTED;

    if (DmIsRunningWinPE() && !DmIsEnabledInWinPE())
        return ERROR_NOT_SUPPORTED;

    g_PlatformModule = LoadLibraryW(L"WudfPlatform.dll");
    if (g_PlatformModule == NULL)
        return GetLastError();

    GetPlatform = (PFN_WUDFDM_GET_PLATFORM)GetProcAddress(g_PlatformModule, "GetAndInitializePlatformObject");
    InitPlatform = (PFN_WUDFDM_INIT_PLATFORM)GetProcAddress(g_PlatformModule, "InitializePlatformLibrary");
    g_ShutdownPlatform = (PFN_WUDFDM_SHUTDOWN_PLATFORM)GetProcAddress(g_PlatformModule, "ShutdownPlatformLibrary");
    if (GetPlatform == NULL || InitPlatform == NULL || g_ShutdownPlatform == NULL)
    {
        Error = GetLastError();
        goto Fail;
    }

    Result = DmInitializePlatform(GetPlatform, InitPlatform);
    if (FAILED(Result))
    {
        DPRINT1("WUDF: Platform initialization failed 0x%lx\n", Result);
        Error = (DWORD)Result;
        goto Fail;
    }

    Manager = new WudfDriverManager();
    if (Manager == NULL)
    {
        Error = ERROR_NOT_ENOUGH_MEMORY;
        goto Fail;
    }

    Error = Manager->Initialize(NULL);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("WUDF: Driver manager start failed (%lu)\n", Error);
        Manager->MarkForDelete();
        delete Manager;
        g_DriverManager = NULL;
        goto Fail;
    }

    g_DriverManager = Manager;
    DPRINT1("WUDF: Driver manager listening\n");
    return ERROR_SUCCESS;

Fail:
    if (g_Platform != NULL)
        DmShutdownPlatform();

    FreeLibrary(g_PlatformModule);
    g_PlatformModule = NULL;
    return Error;
}

VOID
WINAPI
TearDownWudfDriverManager(VOID)
{
    if (g_DriverManager != NULL)
    {
        g_DriverManager->MarkForDelete();
        delete g_DriverManager;
        g_DriverManager = NULL;
    }

    if (g_Platform != NULL)
        DmShutdownPlatform();

    if (g_PlatformModule != NULL)
    {
        FreeLibrary(g_PlatformModule);
        g_PlatformModule = NULL;
    }
}
