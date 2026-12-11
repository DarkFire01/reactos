/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Devnode tracking and host process launch for the UMDF driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "wudfdmp.h"

#include <aclapi.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static const WCHAR WudfServicesPath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF\\Services";
static const WCHAR WudfDebugModePath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF\\DebugMode";

/* Reload the debug mode key at most this often, in 100 ns units */
#define WUDFDM_DEBUG_RELOAD_INTERVAL 10000000ULL

/* FUNCTIONS ****************************************************************/

static
NTSTATUS
DmStatusFromWin32(
    _In_ LONG Error)
{
    if (Error == ERROR_SUCCESS)
        return STATUS_SUCCESS;

    if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    if (Error == ERROR_NOT_ENOUGH_MEMORY || Error == ERROR_OUTOFMEMORY)
        return STATUS_NO_MEMORY;

    if (Error == ERROR_ACCESS_DENIED)
        return STATUS_ACCESS_DENIED;

    return STATUS_UNSUCCESSFUL;
}

static
ULONGLONG
DmFileTimeValue(
    _In_ const FILETIME *Time)
{
    return ((ULONGLONG)Time->dwHighDateTime << 32) | Time->dwLowDateTime;
}

/**
 * @brief Opens WUDF\Services\<Name> for reading.
 */
LONG
DmOpenServiceKey(
    _In_ PCWSTR Name,
    _Out_ PHKEY Key)
{
    HKEY Services;
    LONG Error;

    *Key = NULL;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, WudfServicesPath, 0, KEY_READ, &Services);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = RegOpenKeyExW(Services, Name, 0, KEY_READ, Key);
    RegCloseKey(Services);

    if (Error != ERROR_SUCCESS)
        *Key = NULL;

    return Error;
}

/**
 * @brief Host timeout for a host GUID; a host set to break into the debugger never times out.
 */
NTSTATUS
DmQueryProcessTimeout(
    _In_ PCWSTR HostGuid,
    _In_ ULONG DefaultSeconds,
    _Out_ PULONG Seconds)
{
    ULONG BreakOnStart = 0;
    ULONG BreakOnLoad = 0;
    HKEY Key;
    LONG Error;

    Error = DmOpenServiceKey(HostGuid, &Key);
    if (Error != ERROR_SUCCESS)
        return DmStatusFromWin32(Error);

    if (!DmQueryDword(Key, L"HostProcessDbgBreakOnStart", &BreakOnStart))
        BreakOnStart = 0;

    if (!DmQueryDword(Key, L"HostProcessDbgBreakOnDriverLoad", &BreakOnLoad))
        BreakOnLoad = 0;

    RegCloseKey(Key);

    *Seconds = (BreakOnStart != 0 || BreakOnLoad != 0) ? MAXULONG : DefaultSeconds;
    return STATUS_SUCCESS;
}

/**
 * @brief Finds an image the way the driver manager does: lower case, searched from System32.
 * kb also accepts the \SystemRoot\ prefix kernel style paths use.
 */
PWSTR
DmLocateImage(
    _In_ PCWSTR Path)
{
    static const WCHAR SystemRootPrefix[] = L"\\systemroot\\";
    WCHAR SystemDirectory[MAX_PATH];
    WCHAR Expanded[MAX_PATH];
    PWSTR Lower;
    PWSTR Found;
    PWSTR FilePart;
    DWORD Cch;

    Lower = DmDuplicateString(Path);
    if (Lower == NULL)
        return NULL;

    _wcslwr(Lower);

    if (_wcsnicmp(Lower, SystemRootPrefix, RTL_NUMBER_OF(SystemRootPrefix) - 1) == 0)
    {
        Cch = GetSystemWindowsDirectoryW(Expanded, RTL_NUMBER_OF(Expanded));
        if (Cch == 0 || Cch >= RTL_NUMBER_OF(Expanded) ||
            FAILED(StringCchCatW(Expanded, RTL_NUMBER_OF(Expanded), L"\\")) ||
            FAILED(StringCchCatW(Expanded,
                                 RTL_NUMBER_OF(Expanded),
                                 Lower + RTL_NUMBER_OF(SystemRootPrefix) - 1)))
        {
            DmFreeString(Lower);
            return NULL;
        }
    }
    else
    {
        Cch = ExpandEnvironmentStringsW(Lower, Expanded, RTL_NUMBER_OF(Expanded));
        if (Cch == 0 || Cch > RTL_NUMBER_OF(Expanded))
        {
            DmFreeString(Lower);
            return NULL;
        }
    }

    DmFreeString(Lower);

    Cch = GetSystemDirectoryW(SystemDirectory, RTL_NUMBER_OF(SystemDirectory));
    if (Cch == 0 || Cch >= RTL_NUMBER_OF(SystemDirectory))
        return NULL;

    Cch = SearchPathW(SystemDirectory, Expanded, NULL, 0, NULL, NULL);
    if (Cch == 0)
    {
        DPRINT1("WUDF: Image %S not found (%lu)\n", Expanded, GetLastError());
        return NULL;
    }

    Found = DmAllocateString(Cch + 1);
    if (Found == NULL)
        return NULL;

    if (SearchPathW(SystemDirectory, Expanded, NULL, Cch + 1, Found, &FilePart) == 0)
    {
        DmFreeString(Found);
        return NULL;
    }

    return Found;
}

/* Devnodes */

DmDevNode::DmDevNode(
    _In_ WUDF_SERVICE_TYPE ServiceType,
    _In_ ULONG DefaultTimeoutSeconds)
{
    InitializeListHead(&m_Link);
    m_Listed = FALSE;
    m_PdoName = NULL;
    m_KernelServiceName = NULL;
    m_InstanceId = NULL;
    m_ServiceType = ServiceType;
    m_DriverCount = 0;
    m_Drivers = NULL;
    m_HostGuid = NULL;
    m_HostTimeoutSeconds = DefaultTimeoutSeconds;
    m_SharingEnabled = 1;
    m_HostPriority = WUDFDM_PRIORITY_NORMAL;
    m_DeviceGroupId = NULL;
    m_Group = NULL;
    m_LeftPool = FALSE;
    m_RestartInOwnProcess = FALSE;
    m_TagFlags = 0;
    m_DebugFlags = 0;
    m_UnhandledExceptionMode = 0;
    m_DumpMode = 0;
    m_RestartCount = 0;
    m_LastRestartTick = 0;
    m_Process = NULL;
    m_References = 1;
    m_DriverList = NULL;
}

DmDevNode::~DmDevNode(VOID)
{
    ULONG Index;

    ASSERT(m_Process == NULL);
    ASSERT(!m_Listed);

    for (Index = 0; Index < m_DriverCount && m_Drivers != NULL; Index++)
    {
        DmFreeString(m_Drivers[Index].Name);
        DmFreeString(m_Drivers[Index].HostGuid);
        DmFreeString(m_Drivers[Index].ImagePath);
    }

    if (m_Drivers != NULL)
        HeapFree(GetProcessHeap(), 0, m_Drivers);

    DmFreeString(m_DriverList);
    DmFreeString(m_Group);
    DmFreeString(m_DeviceGroupId);
    DmFreeString(m_InstanceId);
    DmFreeString(m_KernelServiceName);
    DmFreeString(m_PdoName);
}

ULONG
DmDevNode::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
DmDevNode::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

BOOLEAN
DmDevNode::IsCompanion(VOID) const
{
    return (m_ServiceType >= WudfServiceTypeCompanion && m_ServiceType <= WudfServiceTypeCompanionNonSecure);
}

BOOLEAN
DmDevNode::IsCurrentlyPooled(VOID) const
{
    return (m_Group != NULL && !m_LeftPool);
}

/**
 * @brief Same PDO, and for companions the same kernel service as well.
 */
BOOLEAN
DmDevNode::Matches(
    _In_ PCWSTR PdoName,
    _In_ WUDF_SERVICE_TYPE ServiceType,
    _In_opt_ PCWSTR KernelServiceName) const
{
    BOOLEAN WantCompanion;

    if (wcscmp(m_PdoName, PdoName) != 0)
        return FALSE;

    if (ServiceType == WudfServiceTypeDriver && m_ServiceType == WudfServiceTypeDriver)
        return TRUE;

    WantCompanion = (ServiceType >= WudfServiceTypeCompanion && ServiceType <= WudfServiceTypeCompanionNonSecure);
    if (!WantCompanion || !IsCompanion())
        return FALSE;

    if (KernelServiceName == NULL || m_KernelServiceName == NULL)
        return FALSE;

    return (wcscmp(m_KernelServiceName, KernelServiceName) == 0);
}

/**
 * @brief Finds the present device whose PDO name is ours.
 */
NTSTATUS
DmDevNode::FindDeviceInfo(
    _Out_ HDEVINFO *List,
    _Out_ PSP_DEVINFO_DATA Device)
{
    SIZE_T NameCb = (wcslen(m_PdoName) + 1) * sizeof(WCHAR);
    PWSTR Name;
    HDEVINFO Devices;
    DWORD ReturnedCb;
    DWORD Index;

    *List = INVALID_HANDLE_VALUE;

    Name = DmAllocateString(NameCb / sizeof(WCHAR) + 1);
    if (Name == NULL)
        return STATUS_NO_MEMORY;

    Devices = g_DevApi.GetClassDevs(NULL, NULL, NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (Devices == INVALID_HANDLE_VALUE)
    {
        DPRINT1("WUDF: Device list failed (%lu)\n", GetLastError());
        DmFreeString(Name);
        return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(Device, sizeof(*Device));
    Device->cbSize = sizeof(*Device);

    for (Index = 0; g_DevApi.EnumDeviceInfo(Devices, Index, Device); Index++)
    {
        ReturnedCb = 0;
        if (!g_DevApi.GetDeviceRegistryProperty(Devices,
                                                Device,
                                                SPDRP_PHYSICAL_DEVICE_OBJECT_NAME,
                                                NULL,
                                                (PBYTE)Name,
                                                (DWORD)NameCb,
                                                &ReturnedCb))
        {
            continue;
        }

        if (ReturnedCb == NameCb && wcscmp(Name, m_PdoName) == 0)
        {
            DmFreeString(Name);
            *List = Devices;
            return STATUS_SUCCESS;
        }
    }

    DmFreeString(Name);
    g_DevApi.DestroyDeviceInfoList(Devices);
    return STATUS_UNSUCCESSFUL;
}

/**
 * @brief Lets the LocalService host read the device's hardware key.
 */
VOID
DmDevNode::GrantHostKeyAccess(
    _In_ HDEVINFO List,
    _In_ PSP_DEVINFO_DATA Device)
{
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    EXPLICIT_ACCESS_W Access;
    PACL Current = NULL;
    PACL Updated = NULL;
    DWORD SidCb = sizeof(SidBuffer);
    HKEY Key;

    if (!CreateWellKnownSid(WinLocalServiceSid, NULL, SidBuffer, &SidCb))
        return;

    Key = g_DevApi.OpenDevRegKey(List, Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ | WRITE_DAC | WRITE_OWNER);
    if (Key == INVALID_HANDLE_VALUE)
        return;

    if (GetSecurityInfo(Key,
                        SE_REGISTRY_KEY,
                        DACL_SECURITY_INFORMATION,
                        NULL,
                        NULL,
                        &Current,
                        NULL,
                        &Descriptor) == ERROR_SUCCESS)
    {
        RtlZeroMemory(&Access, sizeof(Access));
        Access.grfAccessPermissions = KEY_READ;
        Access.grfAccessMode = GRANT_ACCESS;
        Access.grfInheritance = NO_INHERITANCE;
        Access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        Access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        Access.Trustee.ptstrName = (LPWSTR)SidBuffer;

        if (SetEntriesInAclW(1, &Access, Current, &Updated) == ERROR_SUCCESS)
        {
            SetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, Updated, NULL);
            LocalFree(Updated);
        }

        LocalFree(Descriptor);
    }

    RegCloseKey(Key);
}

/**
 * @brief Reads WUDF\Services\<name> for every DriverList entry.
 */
BOOLEAN
DmDevNode::LoadDriverServices(VOID)
{
    PDM_DRIVER_SERVICE Driver;
    PCWSTR Entry;
    PWSTR ImageName;
    PWSTR Slash;
    HKEY Key;
    ULONG Count = 0;
    ULONG Index;
    SIZE_T Cch;

    for (Entry = m_DriverList; *Entry != UNICODE_NULL; Entry += wcslen(Entry) + 1)
        Count += 1;

    if (Count == 0)
    {
        DPRINT1("WUDF: %S has an empty driver list\n", m_PdoName);
        return FALSE;
    }

    m_Drivers = (PDM_DRIVER_SERVICE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(*m_Drivers));
    if (m_Drivers == NULL)
        return FALSE;

    m_DriverCount = Count;

    Entry = m_DriverList;
    for (Index = 0; Index < Count; Index++, Entry += wcslen(Entry) + 1)
    {
        Driver = &m_Drivers[Index];

        Driver->Name = DmDuplicateString(Entry);
        if (Driver->Name == NULL)
            return FALSE;

        if (DmOpenServiceKey(Entry, &Key) != ERROR_SUCCESS)
        {
            DPRINT1("WUDF: No WUDF service key for %S\n", Entry);
            return FALSE;
        }

        if (!DmQueryDword(Key, L"UmdfServiceType", &Driver->ServiceType))
            Driver->ServiceType = WudfServiceTypeDriver;

        if (Driver->ServiceType >= WudfServiceTypeInvalid)
        {
            RegCloseKey(Key);
            return FALSE;
        }

        Driver->HostGuid = DmQueryString(Key, L"HostProcessGUID");
        if (Driver->HostGuid == NULL)
        {
            if (Driver->ServiceType == WudfServiceTypeDriver)
                Driver->HostGuid = DmDuplicateString(g_DriverManager->DefaultHostProcessGuid());
            else
                Driver->HostGuid = DmDuplicateString(WUDFDM_COMPANION_HOST_GUID);
        }

        if (Driver->HostGuid == NULL || !DmIsGuidString(Driver->HostGuid))
        {
            DPRINT1("WUDF: %S has no usable host GUID\n", Entry);
            RegCloseKey(Key);
            return FALSE;
        }

        /* Without ImagePath the driver is <service>.DLL next to the system binaries */
        ImageName = DmQueryString(Key, L"ImagePath");
        if (ImageName == NULL)
        {
            Cch = wcslen(Entry) + RTL_NUMBER_OF(L".DLL");
            ImageName = DmAllocateString(Cch);
            if (ImageName == NULL || FAILED(StringCchPrintfW(ImageName, Cch, L"%s.DLL", Entry)))
            {
                DmFreeString(ImageName);
                RegCloseKey(Key);
                return FALSE;
            }
        }

        Driver->ImagePath = DmLocateImage(ImageName);
        DmFreeString(ImageName);
        if (Driver->ImagePath == NULL)
        {
            RegCloseKey(Key);
            return FALSE;
        }

        Slash = wcsrchr(Driver->ImagePath, L'\\');
        Driver->BinaryName = (Slash != NULL) ? Slash + 1 : Driver->ImagePath;

        if (!DmQueryDword(Key, L"WdfMajorVersion", &Driver->MajorVersion))
            Driver->MajorVersion = 0;

        if (!DmQueryDword(Key, L"WdfMinorVersion", &Driver->MinorVersion))
            Driver->MinorVersion = 0;

        RegCloseKey(Key);

        m_DebugFlags |= g_DriverManager->DebugModeForBinary(Driver->BinaryName) &
                        (WUDF_DEBUG_MODE_ENABLED | WUDF_DEBUG_MODE_NO_POOLING | WUDF_DEBUG_MODE_NO_TIMEOUTS);
    }

    /* Every driver of the stack has to agree on the host */
    for (Index = 1; Index < Count; Index++)
    {
        if (wcscmp(m_Drivers[Index].HostGuid, m_Drivers[0].HostGuid) != 0)
        {
            DPRINT1("WUDF: %S mixes host GUIDs\n", m_PdoName);
            return FALSE;
        }

        if (!IsCompanion() && m_Drivers[Index].ServiceType != WudfServiceTypeDriver)
            return FALSE;
    }

    if (IsCompanion())
    {
        if (Count != 1 || m_Drivers[0].ServiceType == WudfServiceTypeDriver)
            return FALSE;

        m_ServiceType = (WUDF_SERVICE_TYPE)m_Drivers[0].ServiceType;
    }
    else if (m_Drivers[0].ServiceType != WudfServiceTypeDriver)
    {
        return FALSE;
    }

    m_HostGuid = m_Drivers[0].HostGuid;
    return TRUE;
}

/**
 * @brief Reads the device's Device Parameters\WUDF key and the services it names.
 */
BOOLEAN
DmDevNode::LoadRegistrySettings(
    _In_ HDEVINFO List,
    _In_ PSP_DEVINFO_DATA Device)
{
    HKEY DeviceKey;
    HKEY WudfKey = NULL;
    HKEY Configurations;
    HKEY Companion;
    DWORD Type = 0;
    DWORD Size;
    ULONG Value;
    BOOLEAN Loaded = FALSE;

    DeviceKey = g_DevApi.OpenDevRegKey(List, Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (DeviceKey == INVALID_HANDLE_VALUE)
        return FALSE;

    if (RegOpenKeyExW(DeviceKey, L"WUDF", 0, KEY_READ, &WudfKey) != ERROR_SUCCESS)
    {
        DPRINT1("WUDF: %S has no WUDF key\n", m_PdoName);
        RegCloseKey(DeviceKey);
        return FALSE;
    }

    if (!IsCompanion())
    {
        m_DriverList = DmQueryString(WudfKey, L"DriverList");
        if (m_DriverList == NULL)
            goto Exit;

        if (DmQueryDword(WudfKey, L"HostTimeoutSeconds", &Value))
            m_HostTimeoutSeconds = Value;

        if (!DmQueryDword(WudfKey, L"HostProcessSharingEnabled", &m_SharingEnabled))
            m_SharingEnabled = 1;

        if (!DmQueryDword(WudfKey, L"HostPriority", &m_HostPriority) ||
            (m_HostPriority != WUDFDM_PRIORITY_NORMAL && m_HostPriority != WUDFDM_PRIORITY_HIGH))
        {
            m_HostPriority = WUDFDM_PRIORITY_NORMAL;
        }
    }
    else
    {
        /* Companions list their service under CompanionConfigurations\<kernel service> */
        if (m_KernelServiceName == NULL ||
            RegOpenKeyExW(WudfKey, L"CompanionConfigurations", 0, KEY_READ, &Configurations) != ERROR_SUCCESS)
        {
            goto Exit;
        }

        if (RegOpenKeyExW(Configurations, m_KernelServiceName, 0, KEY_READ, &Companion) != ERROR_SUCCESS)
        {
            RegCloseKey(Configurations);
            goto Exit;
        }

        RegCloseKey(Configurations);
        m_DriverList = DmQueryString(Companion, L"CompanionServiceList");
        RegCloseKey(Companion);
        if (m_DriverList == NULL)
            goto Exit;

        m_HostPriority = WUDFDM_PRIORITY_HIGH;
    }

    if (!LoadDriverServices())
        goto Exit;

    if (m_DriverCount > g_DriverManager->NumDeviceStacksMax())
    {
        DPRINT1("WUDF: %S stacks %lu drivers, more than allowed\n", m_PdoName, m_DriverCount);
        goto Exit;
    }

    /* An explicit group must be a real string and not one of the default pool names */
    Size = 0;
    if (RegQueryValueExW(WudfKey, L"DeviceGroupId", NULL, &Type, NULL, &Size) == ERROR_SUCCESS)
    {
        if (Type != REG_SZ || Size <= sizeof(WCHAR))
            goto Exit;

        m_DeviceGroupId = DmQueryString(WudfKey, L"DeviceGroupId");
        if (m_DeviceGroupId == NULL || m_DeviceGroupId[0] == UNICODE_NULL)
            goto Exit;

        if (wcscmp(m_DeviceGroupId, WUDFDM_POOL_DEFAULT) == 0 ||
            wcscmp(m_DeviceGroupId, WUDFDM_POOL_HIGH) == 0)
        {
            DPRINT1("WUDF: %S names a reserved pool\n", m_PdoName);
            goto Exit;
        }

        m_Group = DmDuplicateString(m_DeviceGroupId);
        if (m_Group == NULL)
            goto Exit;
    }

    if (DmQueryDword(WudfKey, L"AutoRestartDeviceInOwnProcess", &Value))
        m_RestartInOwnProcess = (Value != 0);
    else
        m_RestartInOwnProcess = (m_DeviceGroupId == NULL) ? g_DriverManager->RestartInOwnProcessByDefault() : FALSE;

    Loaded = TRUE;

Exit:
    RegCloseKey(WudfKey);
    RegCloseKey(DeviceKey);
    return Loaded;
}

/**
 * @brief Looks the PDO up in the device tree and reads its UMDF configuration.
 */
NTSTATUS
DmDevNode::Initialize(
    _In_ PCWSTR PdoName,
    _In_opt_ PCWSTR KernelServiceName)
{
    SP_DEVINFO_DATA Device;
    HDEVINFO List;
    DWORD Cch = 0;
    NTSTATUS Status;

    m_PdoName = DmDuplicateString(PdoName);
    if (m_PdoName == NULL)
        return STATUS_NO_MEMORY;

    if (KernelServiceName != NULL)
    {
        m_KernelServiceName = DmDuplicateString(KernelServiceName);
        if (m_KernelServiceName == NULL)
            return STATUS_NO_MEMORY;
    }

    if (!DmBindDeviceApi())
        return STATUS_UNSUCCESSFUL;

    Status = FindDeviceInfo(&List, &Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDF: No present device for %S\n", PdoName);
        return Status;
    }

    g_DevApi.GetDeviceInstanceId(List, &Device, NULL, 0, &Cch);
    m_InstanceId = DmAllocateString(Cch + 1);
    if (m_InstanceId == NULL ||
        !g_DevApi.GetDeviceInstanceId(List, &Device, m_InstanceId, Cch + 1, NULL))
    {
        g_DevApi.DestroyDeviceInfoList(List);
        return STATUS_UNSUCCESSFUL;
    }

    GrantHostKeyAccess(List, &Device);

    if (!LoadRegistrySettings(List, &Device))
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;

    g_DevApi.DestroyDeviceInfoList(List);

    DPRINT1("WUDF: Devnode %S (%S) host %S, %lu drivers, timeout %lu, 0x%lx\n",
            m_InstanceId,
            m_PdoName,
            (m_HostGuid != NULL) ? m_HostGuid : L"(none)",
            m_DriverCount,
            m_HostTimeoutSeconds,
            Status);
    return Status;
}

/**
 * @brief Puts a new driver devnode into a default pool when sharing rules allow it.
 */
NTSTATUS
DmDevNode::SetDefaultProcessSharing(
    _In_ ULONG SharingMode)
{
    BOOLEAN DriversAllowPooling = TRUE;
    PCWSTR Pool;
    ULONG Index;

    for (Index = 0; Index < m_DriverCount; Index++)
    {
        if (!DmDriverAllowsPooling(m_Drivers[Index].MajorVersion, m_Drivers[Index].MinorVersion))
            DriversAllowPooling = FALSE;
    }

    Pool = DmPickDefaultPool(SharingMode,
                             (m_Group != NULL),
                             (m_SharingEnabled != 0),
                             m_HostPriority,
                             DriversAllowPooling,
                             &m_TagFlags);
    if (Pool == NULL)
        return STATUS_SUCCESS;

    m_Group = DmDuplicateString(Pool);
    return (m_Group != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/**
 * @brief Debug mode without pooling drops the group.
 * The error tag overrides of AutoRestartDeviceInOwnProcess are not kept on kb.
 */
VOID
DmDevNode::ApplyPoolPolicyOverrides(VOID)
{
    if (m_Group == NULL)
        return;

    if (m_DebugFlags & WUDF_DEBUG_MODE_NO_POOLING)
    {
        DmFreeString(m_Group);
        m_Group = NULL;
    }
}

/**
 * @brief Finds or starts the host for this devnode and hands it to the reflector.
 */
NTSTATUS
DmDevNode::LoadProcess(VOID)
{
    DmHostProcess *Process = NULL;
    NTSTATUS Status;

    Status = g_DriverManager->FindOrLaunchHost(this, &Process);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Process->m_HostPriority != m_HostPriority)
    {
        DPRINT1("WUDF: Host priority %lu does not match %S\n", Process->m_HostPriority, m_PdoName);
        g_DriverManager->DetachHost(Process);
        return STATUS_INVALID_GROUP_ATTRIBUTES;
    }

    m_Process = Process;
    m_HostTimeoutSeconds = Process->m_TimeoutSeconds;

    if (!g_DriverManager->SetRdProcessId(Process, this))
    {
        m_Process = NULL;
        g_DriverManager->DetachHost(Process);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (m_DebugFlags & WUDF_DEBUG_MODE_ENABLED)
        InterlockedIncrement(&Process->m_DebugDevNodes);

    DPRINT1("WUDF: %S runs in host %lu\n", m_PdoName, Process->m_Info.dwProcessId);
    return STATUS_SUCCESS;
}

VOID
DmDevNode::UnloadProcess(VOID)
{
    DmHostProcess *Process = m_Process;

    if (Process == NULL)
        return;

    if (m_DebugFlags & WUDF_DEBUG_MODE_ENABLED)
        InterlockedDecrement(&Process->m_DebugDevNodes);

    m_Process = NULL;
    g_DriverManager->DetachHost(Process);
}

/**
 * @brief Counts a host failure; a pooled device that keeps failing moves to a host of its own.
 */
VOID
DmDevNode::UpdateRestartParameters(VOID)
{
    ULONGLONG Now = GetTickCount64();

    m_RestartCount += 1;

    if (IsCurrentlyPooled() && m_RestartInOwnProcess)
    {
        if (m_RestartCount > g_DriverManager->PoolRestartLimit())
        {
            m_TagFlags |= WUDFDM_TAG_LEFT_POOL;
            m_RestartCount = 0;
            m_LeftPool = TRUE;
        }
    }
    else if (m_RestartCount > 1 && Now - m_LastRestartTick >= g_DriverManager->MinRunTimeMs())
    {
        /* It ran long enough since the last failure to start counting again */
        m_RestartCount = 1;
    }

    m_LastRestartTick = Now;
}

/* Host processes */

DmHostProcess::DmHostProcess(
    _In_ DmDevNode *Owner,
    _In_ ULONG HostPriority,
    _In_ ULONG TimeoutSeconds)
{
    InitializeListHead(&m_Link);
    m_Listed = FALSE;
    m_Dying = FALSE;
    m_Owner = Owner;
    m_HostGuid = NULL;
    m_Group = NULL;
    RtlZeroMemory(&m_LifetimeId, sizeof(m_LifetimeId));
    m_ImagePath = NULL;
    RtlZeroMemory(&m_Info, sizeof(m_Info));
    m_TimeoutSeconds = TimeoutSeconds;
    m_HostPriority = HostPriority;
    RtlZeroMemory(m_PortNames, sizeof(m_PortNames));
    m_SystemEventPort = NULL;
    m_DebugDevNodes = 0;
    m_DevNodeCount = 0;
    m_References = 1;
    m_Token = NULL;
    m_Profile = NULL;
    m_HostSid = NULL;
    m_ExitWait = NULL;
    m_Terminated = FALSE;
}

DmHostProcess::~DmHostProcess(VOID)
{
    ASSERT(!m_Listed);

    if (m_SystemEventPort != NULL)
    {
        m_SystemEventPort->MarkForDelete();
        m_SystemEventPort->Release();
    }

    if (m_Info.hThread != NULL)
        CloseHandle(m_Info.hThread);

    if (m_Info.hProcess != NULL)
        CloseHandle(m_Info.hProcess);

    if (m_Profile != NULL)
        UnloadUserProfile(m_Token, m_Profile);

    if (m_Token != NULL || m_HostSid != NULL)
        g_PlatformSecurity->FreeHostTokenAndSid(m_Token, m_HostSid);

    DmFreeString(m_ImagePath);
    DmFreeString(m_Group);
    DmFreeString(m_HostGuid);
}

ULONG
DmHostProcess::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
DmHostProcess::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

/**
 * @brief A pooled host serves its group; any other host serves only the devnode that started it.
 */
BOOLEAN
DmHostProcess::Matches(
    _In_ DmDevNode *DevNode,
    _In_opt_ PCWSTR Group) const
{
    if (m_Group != NULL)
        return (Group != NULL && wcscmp(m_Group, Group) == 0);

    if (Group != NULL)
        return FALSE;

    return (m_Owner == DevNode && DevNode->m_HostGuid != NULL && wcscmp(m_HostGuid, DevNode->m_HostGuid) == 0);
}

/**
 * @brief Reads the host image path and timeout of the host GUID.
 */
NTSTATUS
DmHostProcess::LoadRegistrySettings(
    _In_ PCWSTR HostGuid)
{
    PWSTR ImagePath;
    HKEY Key;
    LONG Error;

    Error = DmOpenServiceKey(HostGuid, &Key);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("WUDF: No service key for host %S (%ld)\n", HostGuid, Error);
        return DmStatusFromWin32(Error);
    }

    ImagePath = DmQueryString(Key, L"HostProcessImagePath");
    RegCloseKey(Key);
    if (ImagePath == NULL)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    m_ImagePath = DmLocateImage(ImagePath);
    DmFreeString(ImagePath);
    if (m_ImagePath == NULL)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    return DmQueryProcessTimeout(HostGuid, m_TimeoutSeconds, &m_TimeoutSeconds);
}

/**
 * @brief Names the four host ports \UMDFCommunicationPorts\WUDF\HostProcess-<uuid>.
 */
NTSTATUS
DmHostProcess::CreatePortNames(VOID)
{
    IUMDFLPCInterface *Lpc = g_DriverManager->LpcInterface();
    RPC_WSTR UuidString;
    PCWSTR Base;
    UUID Uuid;
    RPC_STATUS RpcStatus;
    HRESULT Result;
    ULONG Index;

    Base = Lpc->WdfGetLpcPortBaseName(WdfComponentHost);

    for (Index = 0; Index < DmHostPortCount; Index++)
    {
        RpcStatus = UuidCreate(&Uuid);
        if (RpcStatus != RPC_S_OK && RpcStatus != RPC_S_UUID_LOCAL_ONLY)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (UuidToStringW(&Uuid, &UuidString) != RPC_S_OK)
            return STATUS_INSUFFICIENT_RESOURCES;

        Result = StringCchPrintfW(m_PortNames[Index],
                                  WUDFDM_PORT_NAME_CCH,
                                  L"%s\\HostProcess-%s",
                                  Base,
                                  (PWSTR)UuidString);
        RpcStringFreeW(&UuidString);
        if (FAILED(Result))
            return STATUS_NAME_TOO_LONG;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Keeps connecting to the new host's SystemEvent port until it listens or dies.
 */
NTSTATUS
DmHostProcess::WaitForSystemEventPort(
    _In_ BOOLEAN WaitForever)
{
    DrvMgrNotification *Notification = g_DriverManager->Notification();
    ULONG Limit = WaitForever ? INFINITE : m_TimeoutSeconds * 1000;
    ULONG Delay = WUDFDM_CONNECT_FIRST_WAIT_MS;
    ULONG Waited = 0;
    DWORD ExitCode;
    NTSTATUS Status;

    if (m_TimeoutSeconds == MAXULONG)
        Limit = INFINITE;

    if (Limit == 0)
        return STATUS_SUCCESS;

    for (;;)
    {
        Status = Notification->ConnectToHost(m_PortNames[DmHostPortSystemEvent],
                                             UlongToHandle(m_Info.dwProcessId),
                                             &m_SystemEventPort);
        if (NT_SUCCESS(Status))
            return STATUS_SUCCESS;

        m_SystemEventPort = NULL;

        if (WaitForSingleObject(m_Info.hProcess, Delay) == WAIT_OBJECT_0)
        {
            ExitCode = 0;
            GetExitCodeProcess(m_Info.hProcess, &ExitCode);
            DPRINT1("WUDF: Host %lu exited with 0x%lx before it listened\n", m_Info.dwProcessId, ExitCode);
            return Status;
        }

        Waited += Delay;
        Delay *= 2;
        if (Delay > WUDFDM_CONNECT_MAX_WAIT_MS)
            Delay = WUDFDM_CONNECT_MAX_WAIT_MS;

        if (Limit != INFINITE && Waited >= Limit)
        {
            DPRINT1("WUDF: Host %lu never opened its ports (0x%lx)\n", m_Info.dwProcessId, Status);
            return Status;
        }
    }
}

/**
 * @brief Builds the descriptor of the host process: full access for the host, query for administrators.
 */
static
DWORD
DmCreateHostDescriptor(
    _In_ PSID HostSid,
    _Out_ PSECURITY_DESCRIPTOR *Descriptor)
{
    BYTE AdminsBuffer[SECURITY_MAX_SID_SIZE];
    DWORD AdminsCb = sizeof(AdminsBuffer);
    PSECURITY_DESCRIPTOR Created;
    DWORD AclCb;
    PACL Acl;

    *Descriptor = NULL;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminsBuffer, &AdminsCb))
        return GetLastError();

    AclCb = sizeof(ACL) + 2 * FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
            GetLengthSid(HostSid) + GetLengthSid(AdminsBuffer);

    Created = (PSECURITY_DESCRIPTOR)HeapAlloc(GetProcessHeap(),
                                              HEAP_ZERO_MEMORY,
                                              SECURITY_DESCRIPTOR_MIN_LENGTH + AclCb);
    if (Created == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Acl = (PACL)((PUCHAR)Created + SECURITY_DESCRIPTOR_MIN_LENGTH);

    if (!InitializeAcl(Acl, AclCb, ACL_REVISION) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, PROCESS_ALL_ACCESS, HostSid) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, PROCESS_QUERY_INFORMATION, AdminsBuffer) ||
        !InitializeSecurityDescriptor(Created, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(Created, TRUE, Acl, FALSE))
    {
        AclCb = GetLastError();
        HeapFree(GetProcessHeap(), 0, Created);
        return AclCb;
    }

    *Descriptor = Created;
    return ERROR_SUCCESS;
}

/**
 * @brief Starts WUDFHost.exe suspended under LocalService, opens its ports to it and waits for SystemEvent.
 */
NTSTATUS
DmHostProcess::Launch(
    _In_ PCWSTR HostGuid,
    _In_opt_ PCWSTR Group,
    _In_ ULONGLONG HostArgument,
    _In_ BOOLEAN WaitForever)
{
    DrvMgrNotification *Notification = g_DriverManager->Notification();
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_ATTRIBUTES Attributes;
    STARTUPINFOW StartupInfo;
    RPC_WSTR LifetimeId = NULL;
    PWSTR CommandLine = NULL;
    RPC_STATUS RpcStatus;
    DWORD CreationFlags;
    HRESULT Result;
    NTSTATUS Status;
    ULONG Index;

    m_HostGuid = DmDuplicateString(HostGuid);
    if (m_HostGuid == NULL)
        return STATUS_NO_MEMORY;

    if (Group != NULL)
    {
        m_Group = DmDuplicateString(Group);
        if (m_Group == NULL)
            return STATUS_NO_MEMORY;
    }

    Status = LoadRegistrySettings(HostGuid);
    if (!NT_SUCCESS(Status))
        return Status;

    RpcStatus = UuidCreate(&m_LifetimeId);
    if (RpcStatus != RPC_S_OK && RpcStatus != RPC_S_UUID_LOCAL_ONLY)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = CreatePortNames();
    if (!NT_SUCCESS(Status))
        return Status;

    if (UuidToStringW(&m_LifetimeId, &LifetimeId) != RPC_S_OK)
        return STATUS_INSUFFICIENT_RESOURCES;

    CommandLine = DmFormatHostCommandLine(m_ImagePath,
                                          m_HostGuid,
                                          m_PortNames[DmHostPortIoEvent],
                                          m_PortNames[DmHostPortSystemEvent],
                                          m_PortNames[DmHostPortIoCancel],
                                          m_PortNames[DmHostPortNonStateChanging],
                                          (PCWSTR)LifetimeId,
                                          m_Group,
                                          HostArgument);
    RpcStringFreeW(&LifetimeId);
    if (CommandLine == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Result = g_PlatformSecurity->CreateHostTokenAndSid(L"LocalService", L"NT AUTHORITY", &m_Token, &m_HostSid);
    if (Result != S_OK)
    {
        DPRINT1("WUDF: Host logon failed (0x%lx)\n", Result);
        m_Token = NULL;
        m_HostSid = NULL;
        Status = STATUS_LOGON_FAILURE;
        goto Exit;
    }

    if (m_HostSid != NULL && DmCreateHostDescriptor(m_HostSid, &Descriptor) != ERROR_SUCCESS)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.nLength = sizeof(Attributes);
    Attributes.lpSecurityDescriptor = Descriptor;

    LoadHostProfile();

    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);

    CreationFlags = (m_HostPriority == WUDFDM_PRIORITY_HIGH) ? HIGH_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
    CreationFlags |= CREATE_SUSPENDED | CREATE_NEW_CONSOLE;

    DPRINT1("WUDF: Starting %S\n", CommandLine);

    if (!CreateProcessAsUserW(m_Token,
                              m_ImagePath,
                              CommandLine,
                              &Attributes,
                              NULL,
                              FALSE,
                              CreationFlags,
                              NULL,
                              NULL,
                              &StartupInfo,
                              &m_Info))
    {
        DPRINT1("WUDF: CreateProcessAsUserW failed (%lu)\n", GetLastError());
        RtlZeroMemory(&m_Info, sizeof(m_Info));
        Status = STATUS_UNSUCCESSFUL;
        goto Exit;
    }

    for (Index = 0; Index < DmHostPortCount; Index++)
    {
        Status = Notification->SetAccessControl(m_Info.hProcess, m_PortNames[Index]);
        if (!NT_SUCCESS(Status))
            goto Exit;
    }

    if (ResumeThread(m_Info.hThread) == (DWORD)-1)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Exit;
    }

    Status = WaitForSystemEventPort(WaitForever);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* The wait owns a reference until the host is gone */
    AddRef();
    if (!RegisterWaitForSingleObject(&m_ExitWait,
                                     m_Info.hProcess,
                                     HostExited,
                                     this,
                                     INFINITE,
                                     WT_EXECUTEONLYONCE))
    {
        m_ExitWait = NULL;
        Release();
    }

    DPRINT1("WUDF: Host %lu started for %S\n", m_Info.dwProcessId, (m_Group != NULL) ? m_Group : m_Owner->m_PdoName);

Exit:
    if (!NT_SUCCESS(Status) && m_Info.hProcess != NULL)
    {
        TerminateProcess(m_Info.hProcess, WUDFDM_HOST_KILL_CODE);
        m_Dying = TRUE;
    }

    if (Descriptor != NULL)
        HeapFree(GetProcessHeap(), 0, Descriptor);

    /* Only the token outlives the launch */
    if (m_HostSid != NULL)
    {
        g_PlatformSecurity->FreeHostTokenAndSid(NULL, m_HostSid);
        m_HostSid = NULL;
    }

    DmFreePolicyBuffer(CommandLine);
    return Status;
}

/**
 * @brief Loads the LocalService profile for the host. A host can run without it.
 */
VOID
DmHostProcess::LoadHostProfile(VOID)
{
    PROFILEINFOW Profile;

    RtlZeroMemory(&Profile, sizeof(Profile));
    Profile.dwSize = sizeof(Profile);
    Profile.dwFlags = PI_NOUI;
    Profile.lpUserName = (LPWSTR)L"LocalService";

    if (!LoadUserProfileW(m_Token, &Profile))
    {
        DPRINT1("WUDF: Host profile load failed (%lu)\n", GetLastError());
        return;
    }

    m_Profile = Profile.hProfile;
}

VOID
CALLBACK
DmHostProcess::HostExited(
    _In_opt_ PVOID Context,
    _In_ BOOLEAN TimedOut)
{
    DmHostProcess *Process = (DmHostProcess *)Context;
    DWORD ExitCode = 0;

    UNREFERENCED_PARAMETER(TimedOut);

    GetExitCodeProcess(Process->m_Info.hProcess, &ExitCode);
    DPRINT1("WUDF: Host %lu exited with 0x%lx\n", Process->m_Info.dwProcessId, ExitCode);

    Process->m_Dying = TRUE;
    g_DriverManager->UnlinkHost(Process);

    UnregisterWait(Process->m_ExitWait);
    Process->Release();
}

/**
 * @brief Ends a failed host.
 * @return TRUE when the host could not be confirmed gone.
 */
BOOLEAN
DmHostProcess::Terminate(
    _Inout_ PWUDF_PROBLEM Problem)
{
    BOOLEAN Running = FALSE;
    DWORD ExitCode = 0;
    DWORD Wait;

    if (m_Terminated || m_Info.hProcess == NULL)
        return FALSE;

    m_Terminated = TRUE;
    m_Dying = TRUE;

    GetExitCodeProcess(m_Info.hProcess, &ExitCode);
    Problem->ExitCode = (WDF_HOST_EXIT_CODE)ExitCode;

    DPRINT1("WUDF: Host %lu problem %d, exit 0x%lx, status 0x%lx\n",
            m_Info.dwProcessId,
            Problem->ProblemCode,
            ExitCode,
            Problem->Status);

    if (ExitCode == STILL_ACTIVE && !TerminateProcess(m_Info.hProcess, WUDFDM_HOST_KILL_CODE))
    {
        if (GetLastError() != ERROR_ACCESS_DENIED)
            return TRUE;
    }

    Wait = WaitForSingleObject(m_Info.hProcess, (m_TimeoutSeconds == MAXULONG) ? INFINITE : m_TimeoutSeconds * 1000);
    if (Wait != WAIT_OBJECT_0)
        Running = TRUE;

    return Running;
}

/**
 * @brief Asks a host whose last devnode went away to exit, and ends it if it does not.
 */
VOID
DmHostProcess::Shutdown(VOID)
{
    IUMDFLPCMessage *Message = NULL;
    PWUDFMESSAGE_HEADER Body;
    LARGE_INTEGER Timeout;
    WUDF_PROBLEM Problem;
    DWORD WaitMs;
    NTSTATUS Status = STATUS_SUCCESS;

    if (m_Info.hProcess == NULL || m_Terminated)
        return;

    WaitMs = (m_TimeoutSeconds == MAXULONG) ? INFINITE : m_TimeoutSeconds * 1000;

    if (m_SystemEventPort != NULL)
    {
        DPRINT1("WUDF: Host %lu has no devices left\n", m_Info.dwProcessId);

        Status = g_DriverManager->LpcInterface()->WdfGetLpcMessage(&Message,
                                                                    sizeof(*Body),
                                                                    sizeof(WUDFMESSAGE_REPLY_HEADER),
                                                                    m_SystemEventPort,
                                                                    0,
                                                                    0,
                                                                    NULL,
                                                                    TRUE);
        if (NT_SUCCESS(Status))
        {
            Body = (PWUDFMESSAGE_HEADER)Message->MessageBody(sizeof(*Body));
            Body->Message = WudfMsg_ExitProcess;

            Timeout.QuadPart = (m_TimeoutSeconds == MAXULONG) ? MINLONGLONG : -10000000LL * m_TimeoutSeconds;
            if (Message->SendWait(Timeout, &Status) == NULL)
                WaitMs = 0;

            Message->Release();
        }
        else
        {
            WaitMs = 0;
        }
    }

    if (WaitForSingleObject(m_Info.hProcess, WaitMs) == WAIT_OBJECT_0)
        return;

    DPRINT1("WUDF: Host %lu did not exit (0x%lx)\n", m_Info.dwProcessId, Status);

    RtlZeroMemory(&Problem, sizeof(Problem));
    Problem.ProblemCode = WudfProblem_FailedToExit;
    Problem.Detector = WdfComponentDriverManager;
    Problem.ExitCode = WdfHostExit_CodeUnknown;
    Problem.Operation = WudfOperation_HostShutdown;
    Problem.Status = ERROR_TIMEOUT;
    Terminate(&Problem);
}

/* Driver manager */

/**
 * @brief Finds the devnode of a PDO or creates it, applying the pool policy to new ones.
 */
NTSTATUS
WudfDriverManager::DeviceArrival(
    _In_ PCWSTR PdoName,
    _In_ WUDF_SERVICE_TYPE ServiceType,
    _In_opt_ PCWSTR KernelServiceName,
    _Out_opt_ PBOOLEAN Created,
    _Outptr_ DmDevNode **DevNode)
{
    DmDevNode *Found = NULL;
    PLIST_ENTRY Entry;
    BOOLEAN New = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    *DevNode = NULL;

    EnterCriticalSection(&m_Lock);

    if (m_ReconfigureAllowed && IsListEmpty(&m_DevNodes))
        LoadRegistrySettings();

    for (Entry = m_DevNodes.Flink; Entry != &m_DevNodes; Entry = Entry->Flink)
    {
        Found = CONTAINING_RECORD(Entry, DmDevNode, m_Link);
        if (Found->Matches(PdoName, ServiceType, KernelServiceName))
        {
            Found->AddRef();
            break;
        }

        Found = NULL;
    }

    if (Found == NULL)
    {
        Found = new DmDevNode(ServiceType, m_HostDefaultTimeoutSeconds);
        if (Found == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        Status = Found->Initialize(PdoName, KernelServiceName);
        if (NT_SUCCESS(Status) && !Found->IsCompanion())
            Status = Found->SetDefaultProcessSharing(m_HostProcessSharedByDefault);

        if (!NT_SUCCESS(Status))
        {
            Found->Release();
            Found = NULL;
            goto Exit;
        }

        Found->ApplyPoolPolicyOverrides();

        /* The list keeps one reference, the caller gets another */
        InsertTailList(&m_DevNodes, &Found->m_Link);
        Found->m_Listed = TRUE;
        Found->AddRef();
        New = TRUE;
    }

Exit:
    LeaveCriticalSection(&m_Lock);

    if (Created != NULL)
        *Created = New;

    *DevNode = Found;
    return Status;
}

VOID
WudfDriverManager::DeviceRemoval(
    _In_ DmDevNode *DevNode)
{
    BOOLEAN Listed;

    DevNode->UnloadProcess();

    EnterCriticalSection(&m_Lock);
    Listed = DevNode->m_Listed;
    if (Listed)
    {
        RemoveEntryList(&DevNode->m_Link);
        DevNode->m_Listed = FALSE;
    }
    LeaveCriticalSection(&m_Lock);

    if (Listed)
        DevNode->Release();
}

/**
 * @brief Returns a live host for the devnode, starting one when no existing host fits.
 */
NTSTATUS
WudfDriverManager::FindOrLaunchHost(
    _In_ DmDevNode *DevNode,
    _Outptr_ DmHostProcess **Process)
{
    PCWSTR Group = DevNode->IsCurrentlyPooled() ? DevNode->m_Group : NULL;
    DmHostProcess *Found = NULL;
    PLIST_ENTRY Entry;
    NTSTATUS Status = STATUS_SUCCESS;

    *Process = NULL;

    EnterCriticalSection(&m_Lock);

    for (Entry = m_Processes.Flink; Entry != &m_Processes; Entry = Entry->Flink)
    {
        Found = CONTAINING_RECORD(Entry, DmHostProcess, m_Link);
        if (!Found->m_Dying && Found->Matches(DevNode, Group))
        {
            Found->AddRef();
            Found->m_DevNodeCount += 1;
            break;
        }

        Found = NULL;
    }

    if (Found == NULL)
    {
        Found = new DmHostProcess(DevNode, DevNode->m_HostPriority, DevNode->m_HostTimeoutSeconds);
        if (Found == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        Status = Found->Launch(DevNode->m_HostGuid,
                               Group,
                               DmHostArgument(DevNode->m_UnhandledExceptionMode, DevNode->m_DumpMode),
                               (DevNode->m_DebugFlags & WUDF_DEBUG_MODE_NO_TIMEOUTS) != 0);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WUDF: Host launch for %S failed (0x%lx)\n", DevNode->m_PdoName, Status);
            Found->Release();
            Found = NULL;
            goto Exit;
        }

        InsertTailList(&m_Processes, &Found->m_Link);
        Found->m_Listed = TRUE;
        Found->AddRef();
        Found->m_DevNodeCount = 1;
    }

Exit:
    LeaveCriticalSection(&m_Lock);

    *Process = Found;
    return Status;
}

VOID
WudfDriverManager::UnlinkHost(
    _In_ DmHostProcess *Process)
{
    BOOLEAN Listed;

    EnterCriticalSection(&m_Lock);
    Listed = Process->m_Listed;
    if (Listed)
    {
        RemoveEntryList(&Process->m_Link);
        Process->m_Listed = FALSE;
    }
    LeaveCriticalSection(&m_Lock);

    if (Listed)
        Process->Release();
}

/**
 * @brief Drops a devnode's hold on its host; the last devnode to go shuts the host down.
 */
VOID
WudfDriverManager::DetachHost(
    _In_ DmHostProcess *Process)
{
    BOOLEAN Last = FALSE;
    BOOLEAN Listed = FALSE;

    EnterCriticalSection(&m_Lock);
    if (Process->m_DevNodeCount != 0)
        Process->m_DevNodeCount -= 1;

    /* Marking it dying first keeps FindOrLaunchHost from handing it out again */
    if (Process->m_DevNodeCount == 0 && !Process->m_Dying)
    {
        Last = TRUE;
        Process->m_Dying = TRUE;
        Listed = Process->m_Listed;
        if (Listed)
        {
            RemoveEntryList(&Process->m_Link);
            Process->m_Listed = FALSE;
        }
    }
    LeaveCriticalSection(&m_Lock);

    if (Last)
        Process->Shutdown();

    if (Listed)
        Process->Release();

    Process->Release();
}

/**
 * @brief TRUE when a CloseProcess cookie still names a devnode on the list.
 */
BOOLEAN
WudfDriverManager::HoldsDevNode(
    _In_opt_ PVOID Cookie)
{
    PLIST_ENTRY Entry;
    BOOLEAN Found = FALSE;

    EnterCriticalSection(&m_Lock);

    for (Entry = m_DevNodes.Flink; Entry != &m_DevNodes; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, DmDevNode, m_Link) == Cookie)
        {
            Found = TRUE;
            break;
        }
    }

    LeaveCriticalSection(&m_Lock);
    return Found;
}

/**
 * @brief Sends the new host's ports to the reflector control device that owns the devnode.
 */
BOOLEAN
WudfDriverManager::SetRdProcessId(
    _In_ DmHostProcess *Process,
    _In_ DmDevNode *DevNode)
{
    PWDFPROCMGMT_IOCTL_SET_PROCESS_ID Request;
    RPC_WSTR LifetimeId = NULL;
    PWSTR ControlName = NULL;
    HANDLE Control;
    SIZE_T Length = 0;
    DWORD Returned = 0;
    BOOL Sent = FALSE;

    if (UuidToStringW(&Process->m_LifetimeId, &LifetimeId) != RPC_S_OK)
        return FALSE;

    Request = DmBuildSetProcessId(Process->m_Info.hProcess,
                                  Process->m_TimeoutSeconds,
                                  DevNode->m_DebugFlags,
                                  DevNode->m_ServiceType,
                                  Process->m_PortNames[DmHostPortIoEvent],
                                  Process->m_PortNames[DmHostPortIoCancel],
                                  Process->m_PortNames[DmHostPortSystemEvent],
                                  Process->m_PortNames[DmHostPortNonStateChanging],
                                  (PCWSTR)LifetimeId,
                                  DevNode->m_PdoName,
                                  &Length);
    RpcStringFreeW(&LifetimeId);
    if (Request == NULL)
        return FALSE;

    EnterCriticalSection(&m_Lock);
    if (DevNode->IsCompanion())
        ControlName = m_ControlObjectNames[WudfServiceTypeCompanion];
    else
        ControlName = m_ControlObjectNames[WudfServiceTypeDriver];

    if (ControlName != NULL)
        ControlName = DmDuplicateString(ControlName);
    LeaveCriticalSection(&m_Lock);

    if (ControlName == NULL)
    {
        DPRINT1("WUDF: No reflector control device to hand host %lu to\n", Process->m_Info.dwProcessId);
        DmFreePolicyBuffer(Request);
        return FALSE;
    }

    Control = CreateFileW(ControlName,
                          GENERIC_READ | GENERIC_WRITE,
                          0,
                          NULL,
                          OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL,
                          NULL);
    if (Control != INVALID_HANDLE_VALUE)
    {
        Sent = DeviceIoControl(Control,
                               WUDF_PROCMGMT_SET_PROCESS_ID,
                               Request,
                               (DWORD)Length,
                               NULL,
                               0,
                               &Returned,
                               NULL);
        if (!Sent)
            DPRINT1("WUDF: Reflector refused host %lu (%lu)\n", Process->m_Info.dwProcessId, GetLastError());

        CloseHandle(Control);
    }
    else
    {
        DPRINT1("WUDF: Opening %S failed (%lu)\n", ControlName, GetLastError());
    }

    DmFreeString(ControlName);
    DmFreePolicyBuffer(Request);
    return (Sent != FALSE);
}

/**
 * @brief Queues a restart of a device whose host failed; FALSE when it should go away instead.
 */
BOOLEAN
WudfDriverManager::PostRestartDevice(
    _In_ DmDevNode *DevNode)
{
    if ((!DevNode->IsCurrentlyPooled() || !DevNode->m_RestartInOwnProcess) &&
        DevNode->m_RestartCount > m_DeviceRestartLimit)
    {
        DPRINT1("WUDF: %S failed too often to restart\n", DevNode->m_PdoName);
        return FALSE;
    }

    if (DevNode->m_DebugFlags & WUDF_DEBUG_MODE_ENABLED)
        return FALSE;

    if (!TrySubmitThreadpoolCallback(RestartFailedDevice, DevNode, &m_CallbackEnvironment))
    {
        DPRINT1("WUDF: Restart of %S could not be queued (%lu)\n", DevNode->m_PdoName, GetLastError());
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Waits for the failed devnode to show its problem, then starts it again.
 * Owns the reference the CloseProcess cookie held.
 */
VOID
CALLBACK
WudfDriverManager::RestartFailedDevice(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context)
{
    DmDevNode *DevNode = (DmDevNode *)Context;
    BOOLEAN Restarted = FALSE;
    DEVINST DevInst;
    ULONG Status;
    ULONG Problem;
    ULONG Poll;

    CallbackMayRunLong(Instance);

    if (DevNode->m_InstanceId != NULL &&
        g_DevApi.LocateDevNode(&DevInst, DevNode->m_InstanceId, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
    {
        for (Poll = 0; Poll < WUDFDM_RESTART_POLLS; Poll++)
        {
            if (g_DevApi.GetDevNodeStatus(&Status, &Problem, DevInst, 0) != CR_SUCCESS)
                break;

            if ((Status & DN_HAS_PROBLEM) || Poll + 1 == WUDFDM_RESTART_POLLS)
            {
                Restarted = (g_DevApi.SetupDevNode(DevInst, CM_SETUP_DEVNODE_READY) == CR_SUCCESS);
                break;
            }

            Sleep(WUDFDM_RESTART_POLL_MS);
        }
    }

    DPRINT1("WUDF: Restart of %S %s\n", DevNode->m_PdoName, Restarted ? "queued" : "failed");

    if (!Restarted)
        g_DriverManager->DeviceRemoval(DevNode);

    DevNode->Release();
}

/**
 * @brief Rereads WUDF\DebugMode when it changed, at most once a second.
 */
VOID
WudfDriverManager::ReloadDebugMode(VOID)
{
    FILETIME Now;
    FILETIME Written;
    HKEY Key;
    ULONG Raw;

    GetSystemTimeAsFileTime(&Now);

    EnterCriticalSection(&m_Lock);

    if (DmFileTimeValue(&Now) - DmFileTimeValue(&m_DebugModeChecked) <= WUDFDM_DEBUG_RELOAD_INTERVAL)
        goto Exit;

    m_DebugModeChecked = Now;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WudfDebugModePath, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        goto Exit;

    if (RegQueryInfoKeyW(Key, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &Written) != ERROR_SUCCESS)
        Written = Now;

    if (CompareFileTime(&m_DebugModeWritten, &Written) < 0)
    {
        m_DebugModeWritten = Written;
        m_DebugMode = 0;
        DmFreeString(m_DebugModeBinaries);
        m_DebugModeBinaries = NULL;

        if (DmQueryDword(Key, L"DebugModeFlags", &Raw))
        {
            m_DebugMode = WudfNormalizeDebugMode(Raw);
            if (m_DebugMode & WUDF_DEBUG_MODE_ENABLED)
                m_DebugModeBinaries = DmQueryString(Key, L"DebugModeBinaries");
        }
    }

    RegCloseKey(Key);

Exit:
    LeaveCriticalSection(&m_Lock);
}

ULONG
WudfDriverManager::DebugModeForBinary(
    _In_ PCWSTR BinaryName)
{
    PCWSTR Entry;
    ULONG Flags = 0;

    EnterCriticalSection(&m_Lock);

    if (m_DebugModeBinaries != NULL)
    {
        for (Entry = m_DebugModeBinaries; *Entry != UNICODE_NULL; Entry += wcslen(Entry) + 1)
        {
            if (_wcsicmp(Entry, BinaryName) == 0)
            {
                Flags = m_DebugMode;
                break;
            }
        }
    }

    LeaveCriticalSection(&m_Lock);
    return Flags;
}

BOOLEAN
WudfDriverManager::TryEnterOpenProcess(VOID)
{
    return (WaitForSingleObject(m_OpenProcessGate, 0) == WAIT_OBJECT_0);
}

VOID
WudfDriverManager::LeaveOpenProcess(VOID)
{
    SetEvent(m_OpenProcessGate);
}
