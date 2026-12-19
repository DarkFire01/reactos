/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver, framework and class extension module table
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

typedef enum _HOST_MODULE_KIND
{
    HostModuleDriver = 1,
    HostModuleFramework,
    HostModuleClass
} HOST_MODULE_KIND;

typedef
NTSTATUS
(NTAPI *PFN_HOST_FX_DRIVER_ENTRY)(
    _In_ PWUDF_LOADER_INTERFACE Loader,
    _In_ PVOID Context,
    _In_ PDRIVER_OBJECT_UM DriverObject,
    _In_ PUNICODE_STRING RegistryPath);

typedef
NTSTATUS
(NTAPI *PFN_HOST_FX_FRAMEWORK_ENTRY)(
    _In_ PWUDF_LOADER_FX_INTERFACE Loader,
    _In_ PVOID Context);

/* One loaded image, shared by every stack and client that uses it */
struct _HOST_LOADED_MODULE
{
    LIST_ENTRY Link;
    LONG References;
    HOST_MODULE_KIND Kind;
    PWSTR ServiceName;
    PWSTR ImagePath;
    PWSTR RegistryPath;
    HMODULE Handle;
    PDRIVER_OBJECT_UM DriverObject;

    /* Framework side of a driver or class module */
    PHOST_LOADED_MODULE Framework;
    LIST_ENTRY FrameworkLink;
    PWDF_BIND_INFO BindInfo;
    PVOID *ComponentGlobals;
    BOOLEAN FrameworkBound;
    BOOLEAN DriverStarted;
    UMDF_VERSION_DATA Version;

    /* Framework modules keep the library record, class modules the class record */
    struct _WDF_LIBRARY_INFO *LibraryInfo;
    PWDF_CLASS_LIBRARY_INFO ClassLibraryInfo;
    BOOLEAN Initialized;
    LIST_ENTRY FrameworkClients;

    /* Class extensions a client is bound to */
    LIST_ENTRY Classes;
};

/* A client bound to a class extension; stored in WDF_CLASS_BIND_INFO.ClassModule */
typedef struct _HOST_CLASS_CLIENT
{
    LIST_ENTRY Link;
    PHOST_LOADED_MODULE Class;
    PHOST_LOADED_MODULE Client;
    PWDF_CLASS_BIND_INFO ClassBindInfo;
} HOST_CLASS_CLIENT, *PHOST_CLASS_CLIENT;

static const WCHAR HostServicesKeyPath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF\\Services";

/* Longest service name a module may have, without the terminator */
#define HOST_MAX_SERVICE_NAME_CCH 256

static
HRESULT
NTAPI
HostLoadModule(
    _In_opt_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR ImagePath,
    _In_ PCWSTR ServiceName,
    _In_ HOST_MODULE_KIND Kind,
    _Out_ PHOST_LOADED_MODULE *Module);

static
VOID
HostUnbindFramework(
    _In_ PHOST_LOADED_MODULE Client);

static
PWSTR
HostDuplicate(
    _In_ PCWSTR Source)
{
    SIZE_T Cch = wcslen(Source) + 1;
    PWSTR Copy = new WCHAR[Cch];

    if (Copy != NULL)
        CopyMemory(Copy, Source, Cch * sizeof(WCHAR));

    return Copy;
}

/* Converts a framework or driver HRESULT the way the host reports it to the reflector */
static
NTSTATUS
HostStatusFromResult(
    _In_ HRESULT Result)
{
    if (Result == S_OK)
        return STATUS_SUCCESS;
    if (Result == E_INVALIDARG || Result == E_POINTER)
        return STATUS_INVALID_PARAMETER;

    /* Customer codes pass as they are, NT codes lose their facility bit */
    if (Result & 0x20000000)
        return (NTSTATUS)Result;
    if (Result & FACILITY_NT_BIT)
        return (NTSTATUS)(Result & ~FACILITY_NT_BIT);

    if (HRESULT_FACILITY(Result) == FACILITY_WIN32)
    {
        if (HRESULT_CODE(Result) == ERROR_OPERATION_ABORTED)
            return STATUS_CANCELLED;
        return (NTSTATUS)(0x80070000 | HRESULT_CODE(Result));
    }

    if (Result == E_NOTIMPL)
        return STATUS_NOT_IMPLEMENTED;
    if (Result == E_NOINTERFACE)
        return STATUS_NOINTERFACE;
    if (SUCCEEDED(Result))
        return STATUS_SUCCESS;

    return STATUS_UNSUCCESSFUL;
}

/**
 * @brief Image path of a WUDF service; the two framework names map to their DLLs.
 */
static
PWSTR
HostImagePathFromService(
    _In_ PCWSTR ServiceName)
{
    WCHAR Path[RTL_NUMBER_OF(HostServicesKeyPath) + 1 + HOST_MAX_SERVICE_NAME_CCH];
    PWSTR Image = NULL;
    DWORD Type = REG_NONE;
    DWORD Cb = 0;
    HKEY Key;

    if (_wcsicmp(ServiceName, L"WUDFx") == 0)
        return HostDuplicate(L"WUDFx.dll");
    if (_wcsicmp(ServiceName, L"WUDFx02000") == 0)
        return HostDuplicate(L"WUDFx02000.dll");

    if (FAILED(StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%s\\%s", HostServicesKeyPath, ServiceName)))
        return NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: no service key for %S\n", ServiceName);
        return NULL;
    }

    if (RegQueryValueExW(Key, L"ImagePath", NULL, &Type, NULL, &Cb) == ERROR_SUCCESS &&
        (Type == REG_SZ || Type == REG_EXPAND_SZ) &&
        Cb >= sizeof(WCHAR))
    {
        Image = new WCHAR[Cb / sizeof(WCHAR) + 1];
        if (Image != NULL)
        {
            if (RegQueryValueExW(Key, L"ImagePath", NULL, &Type, (PBYTE)Image, &Cb) == ERROR_SUCCESS)
            {
                Image[Cb / sizeof(WCHAR)] = UNICODE_NULL;
            }
            else
            {
                delete[] Image;
                Image = NULL;
            }
        }
    }

    RegCloseKey(Key);

    if (Image == NULL)
        HOST_TRACE("WUDFHost: service %S has no ImagePath\n", ServiceName);

    return Image;
}

/* REG_EXPAND_SZ image paths carry %SystemRoot% */
static
PWSTR
HostExpandImagePath(
    _In_ PCWSTR ImagePath)
{
    DWORD Cch = ExpandEnvironmentStringsW(ImagePath, NULL, 0);
    PWSTR Expanded;

    if (Cch == 0)
        return HostDuplicate(ImagePath);

    Expanded = new WCHAR[Cch];
    if (Expanded != NULL && ExpandEnvironmentStringsW(ImagePath, Expanded, Cch) == 0)
    {
        delete[] Expanded;
        Expanded = NULL;
    }

    return Expanded;
}

/**
 * @brief Finds a module by image path and references it; the table lock is taken here.
 */
static
PHOST_LOADED_MODULE
HostFindModule(
    _In_ PCWSTR ImagePath)
{
    PHOST_LOADED_MODULE Found = NULL;
    PHOST_LOADED_MODULE Module;
    PLIST_ENTRY Entry;

    g_ModuleTable.Lock();
    for (Entry = g_ModuleTable.m_Head.Flink; Entry != &g_ModuleTable.m_Head; Entry = Entry->Flink)
    {
        Module = CONTAINING_RECORD(Entry, HOST_LOADED_MODULE, Link);
        if (_wcsicmp(Module->ImagePath, ImagePath) == 0)
        {
            InterlockedIncrement(&Module->References);
            Found = Module;
            break;
        }
    }
    g_ModuleTable.Unlock();

    return Found;
}

static
VOID
HostFreeModuleRecord(
    _In_ PHOST_LOADED_MODULE Module)
{
    if (Module->DriverObject != NULL)
    {
        if (Module->DriverObject->ThreadPoolGroup != NULL)
            CloseThreadpoolCleanupGroup(Module->DriverObject->ThreadPoolGroup);
        delete Module->DriverObject;
    }

    delete[] Module->ServiceName;
    delete[] Module->ImagePath;
    delete[] Module->RegistryPath;
    delete Module;
}

/* Driver objects carry a thread pool environment the framework queues work items on */
static
PDRIVER_OBJECT_UM
HostCreateDriverObject(
    _In_opt_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext)
{
    PDRIVER_OBJECT_UM DriverObject;
    PTP_CLEANUP_GROUP Group;

    DriverObject = new DRIVER_OBJECT_UM;
    if (DriverObject == NULL)
        return NULL;

    ZeroMemory(DriverObject, sizeof(*DriverObject));

    Group = CreateThreadpoolCleanupGroup();
    if (Group == NULL)
    {
        HOST_TRACE("WUDFHost: no cleanup group for a driver object (%lu)\n", GetLastError());
        delete DriverObject;
        return NULL;
    }

    DriverObject->Size = sizeof(*DriverObject);
    DriverObject->DriverLoadContext = LoadContext;
    DriverObject->ThreadPoolEnv.Version = 3;
    DriverObject->ThreadPoolEnv.CleanupGroup = Group;
    DriverObject->ThreadPoolEnv.CallbackPriority = TP_CALLBACK_PRIORITY_NORMAL;
    DriverObject->ThreadPoolEnv.Size = sizeof(DriverObject->ThreadPoolEnv);
    DriverObject->ThreadPoolGroup = Group;

    return DriverObject;
}

/* Loader thunks: the context is always the client's module record */

static
NTSTATUS
NTAPI
HostVersionBind(
    _In_ PVOID Context,
    _In_ PWDF_BIND_INFO BindInfo,
    _Out_ PVOID **ComponentGlobals)
{
    PHOST_LOADED_MODULE Client = (PHOST_LOADED_MODULE)Context;
    PHOST_LOADED_MODULE Framework = NULL;
    HOST_CLIENT_INFO ClientInfo;
    UNICODE_STRING RegistryPath;
    PVOID RegisterContext;
    WCHAR ServiceName[16];
    PWSTR ImagePath = NULL;
    NTSTATUS Status;
    HRESULT Result;

    if (Client == NULL || BindInfo == NULL || ComponentGlobals == NULL)
        return STATUS_INVALID_PARAMETER;

    Client->BindInfo = BindInfo;
    Client->Version.MajorNumber = BindInfo->Version.Major;
    Client->Version.MinorNumber = BindInfo->Version.Minor;
    Client->Version.ServiceNumber = BindInfo->Version.Build;

    /* The component must be a WUDFx framework; 2.x lives in WUDFx<major>000 */
    if (BindInfo->Component == NULL || _wcsnicmp(BindInfo->Component, L"WUDFx", 5) != 0)
    {
        HOST_TRACE("WUDFHost: %S binds to an unknown framework\n", Client->ServiceName);
        return STATUS_NOT_FOUND;
    }

    if (BindInfo->Version.Major == 1)
        Result = StringCchCopyW(ServiceName, RTL_NUMBER_OF(ServiceName), L"WUDFx");
    else
        Result = StringCchPrintfW(ServiceName, RTL_NUMBER_OF(ServiceName), L"WUDFx%02lu000", BindInfo->Version.Major);
    if (FAILED(Result))
        return HostStatusFromResult(Result);

    ImagePath = HostImagePathFromService(ServiceName);
    if (ImagePath == NULL)
        return STATUS_NOT_FOUND;

    Result = HostLoadModule(NULL, ImagePath, ServiceName, HostModuleFramework, &Framework);
    delete[] ImagePath;

    Status = HostStatusFromResult(Result);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: framework %S for %S did not load (0x%lx)\n", ServiceName, Client->ServiceName, Result);
        return Status;
    }

    /* The client keeps the lookup reference for as long as it is linked */
    InsertTailList(&Framework->FrameworkClients, &Client->FrameworkLink);
    Client->Framework = Framework;

    /* The framework reads the service name out of the client's registry path */
    RtlInitUnicodeString(&RegistryPath, Client->RegistryPath);
    ClientInfo.Size = sizeof(ClientInfo);
    ClientInfo.RegistryPath = &RegistryPath;
    RegisterContext = &ClientInfo;

    Status = Framework->LibraryInfo->LibraryRegisterClient(BindInfo, ComponentGlobals, &RegisterContext);
    if (NT_SUCCESS(Status))
    {
        Client->FrameworkBound = TRUE;
        Client->ComponentGlobals = *ComponentGlobals;
        BindInfo->Module = Client;
        HOST_TRACE("WUDFHost: %S bound to %S %lu.%lu\n",
                   Client->ServiceName,
                   ServiceName,
                   BindInfo->Version.Major,
                   BindInfo->Version.Minor);
    }
    else
    {
        HOST_TRACE("WUDFHost: %S was refused by %S (0x%lx)\n", Client->ServiceName, ServiceName, Status);
        HostUnbindFramework(Client);
    }

    return Status;
}

/**
 * @brief Unregisters a client from its framework and unlinks it.
 */
static
VOID
HostUnbindFramework(
    _In_ PHOST_LOADED_MODULE Client)
{
    PHOST_LOADED_MODULE Framework = Client->Framework;

    if (Framework == NULL)
        return;

    if (Client->FrameworkBound && Client->BindInfo != NULL)
    {
        NTSTATUS Status = Framework->LibraryInfo->LibraryUnregisterClient(Client->BindInfo, Client->ComponentGlobals);
        if (!NT_SUCCESS(Status))
            HOST_TRACE("WUDFHost: %S did not unregister (0x%lx)\n", Client->ServiceName, Status);
    }

    RemoveEntryList(&Client->FrameworkLink);
    InitializeListHead(&Client->FrameworkLink);
    Client->FrameworkBound = FALSE;
    Client->Framework = NULL;
    if (Client->BindInfo != NULL)
        Client->BindInfo->Module = NULL;

    HostReleaseModule(Framework);
}

static
NTSTATUS
NTAPI
HostVersionUnbind(
    _In_ PVOID Context,
    _In_ PWDF_BIND_INFO BindInfo,
    _In_ PVOID *ComponentGlobals)
{
    PHOST_LOADED_MODULE Client = (PHOST_LOADED_MODULE)Context;

    UNREFERENCED_PARAMETER(BindInfo);
    UNREFERENCED_PARAMETER(ComponentGlobals);

    if (Client != NULL)
        HostUnbindFramework(Client);

    return STATUS_SUCCESS;
}

/**
 * @brief Drops one client to class binding and the class reference it held.
 */
static
VOID
HostUnbindClassRecord(
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _In_opt_ PVOID *ClientGlobals)
{
    PHOST_CLASS_CLIENT Record = (PHOST_CLASS_CLIENT)ClassBindInfo->ClassModule;
    PHOST_LOADED_MODULE Class;

    if (Record == NULL)
        return;

    Class = Record->Class;
    if (Class != NULL &&
        Class->ClassLibraryInfo != NULL &&
        Class->ClassLibraryInfo->ClassLibraryUnbindClient != NULL)
    {
        Class->ClassLibraryInfo->ClassLibraryUnbindClient(ClassBindInfo, ClientGlobals);
    }

    RemoveEntryList(&Record->Link);
    Record->Client = NULL;
    if (Class != NULL)
        HostReleaseModule(Class);

    delete Record;
    ClassBindInfo->ClassModule = NULL;
}

/*
 * Class extensions are WUDF services named "<class><class major><framework major>",
 * for example IddCx0102. They load on first use and run their own DriverEntry, which
 * registers the class library before the client is bound to it.
 */
static
NTSTATUS
NTAPI
HostVersionBindClass(
    _In_ PVOID Context,
    _In_ PWDF_BIND_INFO BindInfo,
    _In_ PVOID *ClientGlobals,
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo)
{
    PHOST_LOADED_MODULE Client = (PHOST_LOADED_MODULE)Context;
    PHOST_LOADED_MODULE Class = NULL;
    PHOST_CLASS_CLIENT Record;
    WCHAR ServiceName[HOST_MAX_SERVICE_NAME_CCH + 2];
    PWSTR ImagePath;
    NTSTATUS Status;
    HRESULT Result;

    if (Client == NULL || BindInfo == NULL || ClassBindInfo == NULL)
        return STATUS_INVALID_PARAMETER;

    if (ClassBindInfo->ClassName == NULL)
        return STATUS_NOT_FOUND;

    if (wcsnlen(ClassBindInfo->ClassName, 0x102) > 0x101)
        return STATUS_INVALID_PARAMETER;

    Result = StringCchPrintfW(ServiceName,
                              RTL_NUMBER_OF(ServiceName),
                              L"%s%02lu%02lu",
                              ClassBindInfo->ClassName,
                              ClassBindInfo->Version.Major,
                              BindInfo->Version.Major);
    if (FAILED(Result))
        return HostStatusFromResult(Result);

    Record = new HOST_CLASS_CLIENT;
    if (Record == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    ZeroMemory(Record, sizeof(*Record));
    InitializeListHead(&Record->Link);

    ImagePath = HostImagePathFromService(ServiceName);
    if (ImagePath == NULL)
    {
        delete Record;
        return STATUS_NOT_FOUND;
    }

    Result = HostLoadModule(Client->DriverObject != NULL ? Client->DriverObject->DriverLoadContext : NULL,
                            ImagePath,
                            ServiceName,
                            HostModuleClass,
                            &Class);
    delete[] ImagePath;

    Status = HostStatusFromResult(Result);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: class extension %S for %S did not load (0x%lx)\n", ServiceName, Client->ServiceName, Result);
        delete Record;
        return Status;
    }

    /* Client and class must share one framework module */
    if (Class->Framework != Client->Framework)
    {
        HOST_TRACE("WUDFHost: %S and %S are bound to different frameworks\n", ServiceName, Client->ServiceName);
        Status = STATUS_REVISION_MISMATCH;
        goto Exit;
    }

    if (Class->ClassLibraryInfo == NULL || Class->ClassLibraryInfo->ClassLibraryBindClient == NULL)
    {
        HOST_TRACE("WUDFHost: %S did not register a class library\n", ServiceName);
        Status = STATUS_NOT_FOUND;
        goto Exit;
    }

    /* The record keeps its own class reference */
    InterlockedIncrement(&Class->References);
    Record->Class = Class;
    Record->Client = Client;
    Record->ClassBindInfo = ClassBindInfo;
    InsertTailList(&Client->Classes, &Record->Link);
    ClassBindInfo->ClassModule = Record;

    Status = Class->ClassLibraryInfo->ClassLibraryBindClient(ClassBindInfo, ClientGlobals);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: %S refused client %S (0x%lx)\n", ServiceName, Client->ServiceName, Status);
        RemoveEntryList(&Record->Link);
        ClassBindInfo->ClassModule = NULL;
        HostReleaseModule(Class);
        Record = NULL;
        goto Exit;
    }

    HOST_TRACE("WUDFHost: %S bound to class extension %S %lu.%lu\n",
               Client->ServiceName,
               ServiceName,
               ClassBindInfo->Version.Major,
               ClassBindInfo->Version.Minor);
    Record = NULL;

Exit:
    if (Record != NULL)
        delete Record;
    HostReleaseModule(Class);
    return Status;
}

static
VOID
NTAPI
HostVersionUnbindClass(
    _In_ PVOID Context,
    _In_ PWDF_BIND_INFO BindInfo,
    _In_ PVOID *ClientGlobals,
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BindInfo);

    if (ClassBindInfo != NULL)
        HostUnbindClassRecord(ClassBindInfo, ClientGlobals);
}

/**
 * @brief Called from a class extension's DriverEntry; the last path element names its service.
 */
static
NTSTATUS
NTAPI
HostRegisterClassLibrary(
    _In_ PWDF_CLASS_LIBRARY_INFO ClassLibraryInfo,
    _In_ PUNICODE_STRING ServicePath,
    _In_ PCUNICODE_STRING ObjectName)
{
    WCHAR ServiceName[HOST_MAX_SERVICE_NAME_CCH + 1];
    PHOST_LOADED_MODULE Module;
    PWSTR ImagePath;
    USHORT Start;
    USHORT End;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ObjectName);

    if (ClassLibraryInfo == NULL || ServicePath == NULL || ServicePath->Buffer == NULL)
        return STATUS_INVALID_PARAMETER;

    End = ServicePath->Length / sizeof(WCHAR);
    while (End > 0 && ServicePath->Buffer[End - 1] == L'\\')
        End--;

    Start = End;
    while (Start > 0 && ServicePath->Buffer[Start - 1] != L'\\')
        Start--;

    if (End == Start || (ULONG)(End - Start) > HOST_MAX_SERVICE_NAME_CCH)
        return STATUS_INVALID_PARAMETER;

    CopyMemory(ServiceName, &ServicePath->Buffer[Start], (End - Start) * sizeof(WCHAR));
    ServiceName[End - Start] = UNICODE_NULL;

    ImagePath = HostImagePathFromService(ServiceName);
    if (ImagePath == NULL)
        return STATUS_NOT_FOUND;

    Module = HostFindModule(ImagePath);
    delete[] ImagePath;

    /* Only a module still running its DriverEntry as a driver may become a class */
    if (Module == NULL || Module->Kind != HostModuleDriver)
    {
        if (Module != NULL)
            HostReleaseModule(Module);
        return STATUS_NOT_FOUND;
    }

    Module->ClassLibraryInfo = ClassLibraryInfo;
    Status = STATUS_SUCCESS;
    if (ClassLibraryInfo->ClassLibraryInitialize != NULL)
        Status = ClassLibraryInfo->ClassLibraryInitialize();

    if (NT_SUCCESS(Status))
    {
        Module->Initialized = TRUE;
        Module->Kind = HostModuleClass;
        HOST_TRACE("WUDFHost: %S registered class library %lu.%lu\n",
                   ServiceName,
                   ClassLibraryInfo->Version.Major,
                   ClassLibraryInfo->Version.Minor);
    }
    else
    {
        HOST_TRACE("WUDFHost: class library %S did not initialize (0x%lx)\n", ServiceName, Status);
    }

    HostReleaseModule(Module);
    return Status;
}

/* Called by FxFrameworkEntryUm; the context is the framework's module record */
static
NTSTATUS
NTAPI
HostRegisterLibrary(
    _In_ PVOID Context,
    _In_ struct _WDF_LIBRARY_INFO *LibraryInfo)
{
    PHOST_LOADED_MODULE Framework = (PHOST_LOADED_MODULE)Context;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Framework == NULL || LibraryInfo == NULL)
        return STATUS_INVALID_PARAMETER;

    Framework->LibraryInfo = LibraryInfo;
    if (LibraryInfo->LibraryCommission != NULL)
        Status = LibraryInfo->LibraryCommission();

    if (NT_SUCCESS(Status))
        Framework->Initialized = TRUE;
    else
        HOST_TRACE("WUDFHost: framework %S did not commission (0x%lx)\n", Framework->ServiceName, Status);

    return Status;
}

/* Drivers outside the UMDF driver directory and the driver store are refused */
static
HRESULT
HostCheckDriverPath(
    _In_ PCWSTR ImagePath,
    _Outptr_ PWSTR *Canonical)
{
    PWSTR Path = NULL;
    PWSTR Lower;
    SIZE_T Cch = 0;
    HRESULT Result;
    BOOLEAN InStore;

    *Canonical = NULL;

    Result = g_Platform->CanonicalizePath(ImagePath, &Path, &Cch);
    if (FAILED(Result))
    {
        HOST_TRACE("WUDFHost: cannot canonicalize %S (0x%lx)\n", ImagePath, Result);
        return Result;
    }

    Lower = HostDuplicate(Path);
    if (Lower == NULL)
    {
        delete[] Path;
        return E_OUTOFMEMORY;
    }
    _wcslwr(Lower);
    InStore = (wcsstr(Lower, L"\\driverstore\\") != NULL);
    delete[] Lower;

    if (_wcsnicmp(g_DriverRootPath, Path, g_DriverRootPathCch - 1) != 0 && !InStore)
    {
        HOST_TRACE("WUDFHost: %S is outside %S\n", Path, g_DriverRootPath);
        delete[] Path;
        return E_INVALIDARG;
    }

    *Canonical = Path;
    return S_OK;
}

/**
 * @brief Loads an image and runs its framework or driver entry point.
 */
static
HRESULT
HostStartModule(
    _In_opt_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _Inout_ PHOST_LOADED_MODULE Module)
{
    static const DWORD LoadFlags[] = { 0, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS };
    PFN_HOST_FX_FRAMEWORK_ENTRY FrameworkEntry;
    PFN_HOST_FX_DRIVER_ENTRY DriverEntry;
    WUDF_LOADER_FX_INTERFACE FxLoader;
    WUDF_LOADER_INTERFACE Loader;
    UNICODE_STRING RegistryPath;
    PWSTR LoadPath = NULL;
    PWSTR Expanded = NULL;
    NTSTATUS Status;
    HRESULT Result;
    ULONG Attempt;
    DWORD Error = ERROR_MOD_NOT_FOUND;

    if (Module->Kind == HostModuleFramework)
    {
        LoadPath = Module->ImagePath;
    }
    else
    {
        Expanded = HostExpandImagePath(Module->ImagePath);
        if (Expanded == NULL)
            return E_OUTOFMEMORY;

        Result = HostCheckDriverPath(Expanded, &LoadPath);
        delete[] Expanded;
        if (FAILED(Result))
            return Result;
    }

    for (Attempt = 0; Attempt < RTL_NUMBER_OF(LoadFlags); Attempt++)
    {
        Module->Handle = LoadLibraryExW(LoadPath, NULL, LoadFlags[Attempt]);
        if (Module->Handle != NULL)
            break;
        Error = GetLastError();
    }

    if (Module->Handle == NULL)
    {
        HOST_TRACE("WUDFHost: LoadLibrary %S failed (%lu)\n", LoadPath, Error);
        Result = HRESULT_FROM_WIN32(Error);
        goto Exit;
    }

    if (Module->Kind == HostModuleFramework)
    {
        FrameworkEntry = (PFN_HOST_FX_FRAMEWORK_ENTRY)GetProcAddress(Module->Handle, "FxFrameworkEntryUm");
        if (FrameworkEntry == NULL)
        {
            HOST_TRACE("WUDFHost: %S has no FxFrameworkEntryUm\n", LoadPath);
            Result = HRESULT_FROM_WIN32(GetLastError());
            goto Exit;
        }

        ZeroMemory(&FxLoader, sizeof(FxLoader));
        FxLoader.Size = sizeof(FxLoader);
        FxLoader.RegisterLibrary = HostRegisterLibrary;
        FxLoader.pIWudfHost = &g_Host;
        FxLoader.pUMDFPlatform = g_Platform;

        Status = FrameworkEntry(&FxLoader, Module);
        if (!NT_SUCCESS(Status) || Module->LibraryInfo == NULL)
        {
            HOST_TRACE("WUDFHost: framework %S failed to start (0x%lx)\n", LoadPath, Status);
            Result = NT_SUCCESS(Status) ? E_UNEXPECTED : (HRESULT)(Status | FACILITY_NT_BIT);
            goto Exit;
        }

        HOST_TRACE("WUDFHost: framework %S loaded\n", Module->ServiceName);
        Result = S_OK;
        goto Exit;
    }

    /* Only flat C UMDF 2 drivers are supported; UMDF 1 COM drivers have no FxDriverEntryUm */
    DriverEntry = (PFN_HOST_FX_DRIVER_ENTRY)GetProcAddress(Module->Handle, "FxDriverEntryUm");
    if (DriverEntry == NULL)
    {
        HOST_TRACE("WUDFHost: %S has no FxDriverEntryUm\n", LoadPath);
        Result = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        goto Exit;
    }

    Module->DriverObject = HostCreateDriverObject(LoadContext);
    if (Module->DriverObject == NULL)
    {
        Result = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    ZeroMemory(&Loader, sizeof(Loader));
    Loader.Size = sizeof(Loader);
    Loader.VersionBind = HostVersionBind;
    Loader.VersionUnbind = HostVersionUnbind;
    Loader.VersionBindClass = HostVersionBindClass;
    Loader.VersionUnbindClass = HostVersionUnbindClass;
    Loader.RegisterClassLibrary = HostRegisterClassLibrary;
    if (HostReadDwordSetting(NULL, L"DbgPrintOn", 0) == 1)
        Loader.WudfLdrDiags.DiagFlags |= 1;

    RtlInitUnicodeString(&RegistryPath, Module->RegistryPath);

    HOST_TRACE("WUDFHost: calling DriverEntry of %S\n", Module->ServiceName);
    Status = DriverEntry(&Loader, Module, Module->DriverObject, &RegistryPath);

    /* The load context only lives while the driver initializes */
    Module->DriverObject->DriverLoadContext = NULL;

    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: DriverEntry of %S failed (0x%lx)\n", Module->ServiceName, Status);
        Result = (HRESULT)(Status | FACILITY_NT_BIT);
        goto Exit;
    }

    HOST_TRACE("WUDFHost: DriverEntry of %S returned 0x%lx\n", Module->ServiceName, Status);
    Module->DriverStarted = TRUE;
    Result = S_OK;

Exit:
    if (Module->Kind != HostModuleFramework)
        delete[] LoadPath;
    return Result;
}

/**
 * @brief Unloads a module whose last reference is gone; the record is already out of the table.
 */
static
VOID
HostUnloadModule(
    _In_ PHOST_LOADED_MODULE Module)
{
    PHOST_CLASS_CLIENT Record;

    if (Module->DriverStarted && Module->DriverObject->DriverUnload != NULL)
        Module->DriverObject->DriverUnload(Module->DriverObject);

    /* Classes this client used, then the client's framework binding */
    while (!IsListEmpty(&Module->Classes))
    {
        Record = CONTAINING_RECORD(Module->Classes.Flink, HOST_CLASS_CLIENT, Link);
        HostUnbindClassRecord(Record->ClassBindInfo, Module->ComponentGlobals);
    }

    HostUnbindFramework(Module);

    if (Module->Kind == HostModuleClass &&
        Module->ClassLibraryInfo != NULL &&
        Module->ClassLibraryInfo->ClassLibraryDeinitialize != NULL &&
        Module->Initialized)
    {
        Module->ClassLibraryInfo->ClassLibraryDeinitialize();
    }

    if (Module->Kind == HostModuleFramework &&
        Module->LibraryInfo != NULL &&
        Module->LibraryInfo->LibraryDecommission != NULL &&
        Module->Initialized)
    {
        Module->LibraryInfo->LibraryDecommission();
    }

    if (Module->Handle != NULL)
        FreeLibrary(Module->Handle);

    HOST_TRACE("WUDFHost: module %S unloaded\n", Module->ServiceName);
    HostFreeModuleRecord(Module);
}

VOID
NTAPI
HostReleaseModule(
    _In_ PHOST_LOADED_MODULE Module)
{
    BOOLEAN Last = FALSE;

    g_ModuleTable.Lock();
    if (InterlockedDecrement(&Module->References) == 0)
    {
        g_ModuleTable.Remove(&Module->Link);
        Last = TRUE;
    }
    g_ModuleTable.Unlock();

    if (Last)
        HostUnloadModule(Module);
}

static
HRESULT
NTAPI
HostLoadModule(
    _In_opt_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR ImagePath,
    _In_ PCWSTR ServiceName,
    _In_ HOST_MODULE_KIND Kind,
    _Out_ PHOST_LOADED_MODULE *Module)
{
    WCHAR RegistryPath[RTL_NUMBER_OF(HostServicesKeyPath) + 1 + HOST_MAX_SERVICE_NAME_CCH];
    PHOST_LOADED_MODULE Loaded;
    HRESULT Result;

    *Module = HostFindModule(ImagePath);
    if (*Module != NULL)
        return S_OK;

    Loaded = new HOST_LOADED_MODULE;
    if (Loaded == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(Loaded, sizeof(*Loaded));
    Loaded->References = 1;
    InitializeListHead(&Loaded->FrameworkLink);
    InitializeListHead(&Loaded->FrameworkClients);
    InitializeListHead(&Loaded->Classes);

    /* A class extension starts as a driver and turns into a class when it registers */
    Loaded->Kind = (Kind == HostModuleClass) ? HostModuleDriver : Kind;
    Loaded->ServiceName = HostDuplicate(ServiceName);
    Loaded->ImagePath = HostDuplicate(ImagePath);
    if (Loaded->ServiceName == NULL || Loaded->ImagePath == NULL)
    {
        HostFreeModuleRecord(Loaded);
        return E_OUTOFMEMORY;
    }

    if (Kind != HostModuleFramework)
    {
        if (wcslen(ServiceName) > HOST_MAX_SERVICE_NAME_CCH ||
            FAILED(StringCchPrintfW(RegistryPath, RTL_NUMBER_OF(RegistryPath), L"%s\\%s", HostServicesKeyPath, ServiceName)))
        {
            HostFreeModuleRecord(Loaded);
            return E_INVALIDARG;
        }

        Loaded->RegistryPath = HostDuplicate(RegistryPath);
        if (Loaded->RegistryPath == NULL)
        {
            HostFreeModuleRecord(Loaded);
            return E_OUTOFMEMORY;
        }
    }

    /* Insert first so RegisterClassLibrary finds the module during its DriverEntry */
    g_ModuleTable.Insert(&Loaded->Link);

    Result = HostStartModule(LoadContext, Loaded);
    if (FAILED(Result))
    {
        HostReleaseModule(Loaded);
        return Result;
    }

    if (Kind == HostModuleClass && Loaded->Kind != HostModuleClass)
        HOST_TRACE("WUDFHost: %S loaded but registered no class library\n", ServiceName);

    *Module = Loaded;
    return S_OK;
}

HRESULT
NTAPI
HostLoadDriver(
    _In_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR ImagePath,
    _In_ PCWSTR ServiceName,
    _Out_ PHOST_LOADED_MODULE *Module)
{
    HRESULT Result;

    Result = HostLoadModule(LoadContext, ImagePath, ServiceName, HostModuleDriver, Module);
    if (FAILED(Result))
        HOST_TRACE("WUDFHost: driver %S did not load (0x%lx)\n", ServiceName, Result);

    return Result;
}

NTSTATUS
NTAPI
HostCallAddDevice(
    _In_ PHOST_LOADED_MODULE Module,
    _In_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR KernelDeviceName,
    _In_opt_ HKEY PdoKey,
    _In_ PCWSTR ServiceName,
    _In_ PCWSTR InstanceId,
    _In_ ULONG DriverId)
{
    PDRIVER_OBJECT_UM DriverObject = Module->DriverObject;
    NTSTATUS Status;

    if (DriverObject == NULL || DriverObject->AddDevice == NULL)
    {
        HOST_TRACE("WUDFHost: %S has no AddDevice\n", Module->ServiceName);
        return STATUS_INVALID_DEVICE_STATE;
    }

    /* The framework reads the device stack out of the load context during AddDevice */
    DriverObject->DriverLoadContext = LoadContext;
    Status = DriverObject->AddDevice(DriverObject,
                                     NULL,
                                     LoadContext,
                                     KernelDeviceName,
                                     PdoKey,
                                     ServiceName,
                                     InstanceId,
                                     DriverId);
    DriverObject->DriverLoadContext = NULL;

    HOST_TRACE("WUDFHost: AddDevice of %S for %S returned 0x%lx\n", Module->ServiceName, InstanceId, Status);
    return Status;
}

VOID
NTAPI
HostGetModuleVersion(
    _In_ PHOST_LOADED_MODULE Module,
    _Out_ PUMDF_VERSION_DATA Version)
{
    *Version = Module->Version;
}

/* Error reporting asks which kind of module a service or image is; 0 is unknown */
ULONG
NTAPI
HostCheckForIfrInformation(
    _In_opt_ PWSTR ServiceName,
    _Inout_ PWSTR ImagePath)
{
    UNREFERENCED_PARAMETER(ServiceName);
    UNREFERENCED_PARAMETER(ImagePath);
    return 0;
}

HRESULT
NTAPI
HostSearchForMatchingIfrInformation(
    _In_ PWSTR ImagePath,
    _Out_ PUSHORT NumberOfLogs,
    _Out_ PUSHORT SizeOfHeader,
    _Out_ PVOID *LogInformation,
    _Out_ PVOID *LogHeader)
{
    UNREFERENCED_PARAMETER(ImagePath);

    *NumberOfLogs = 0;
    *SizeOfHeader = 0;
    *LogInformation = NULL;
    *LogHeader = NULL;

    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}
