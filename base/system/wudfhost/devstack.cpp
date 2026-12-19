/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device stack messages from the reflector
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

#include <setupapi.h>
#include <cfgmgr32.h>

/* Class extensions name further class extensions; the reflector stops at the same depth */
#define HOST_MAX_EXTENSION_DEPTH 4

/* Longest driver service name a WUDF service key may have */
#define HOST_MAX_SERVICE_CCH 256

static const WCHAR HostDriverServicesPath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF\\Services\\";

static
PVOID
HostAllocate(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

static
VOID
HostFree(
    _In_opt_ PVOID Memory)
{
    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

static
PWSTR
HostCopyString(
    _In_ PCWSTR Source)
{
    SIZE_T Cb = (wcslen(Source) + 1) * sizeof(WCHAR);
    PWSTR Copy = (PWSTR)HostAllocate(Cb);

    if (Copy != NULL)
        CopyMemory(Copy, Source, Cb);

    return Copy;
}

/**
 * @brief Reads a string value; the buffer always ends in two NULs.
 */
static
LONG
HostQueryString(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _Outptr_ PWSTR *Value)
{
    DWORD Found = REG_NONE;
    DWORD Cb = 0;
    PWSTR Buffer;
    LONG Error;

    *Value = NULL;

    Error = RegQueryValueExW(Key, Name, NULL, &Found, NULL, &Cb);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (Found != Type && !(Type == REG_SZ && Found == REG_EXPAND_SZ))
        return ERROR_INVALID_DATA;

    Buffer = (PWSTR)HostAllocate(Cb + 2 * sizeof(WCHAR));
    if (Buffer == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Error = RegQueryValueExW(Key, Name, NULL, &Found, (PBYTE)Buffer, &Cb);
    if (Error != ERROR_SUCCESS)
    {
        HostFree(Buffer);
        return Error;
    }

    *Value = Buffer;
    return ERROR_SUCCESS;
}

static
VOID
HostFreeDeviceStack(
    _In_ PHOST_DEVICE_STACK Stack)
{
    PHOST_MODULE Module;

    /*
     * Devices the framework still owns keep their stack, its strings and its drivers
     * until PnP removal reaches the framework.
     */
    if (Stack->Object != NULL && Stack->Object->HasDevices())
    {
        HOST_TRACE("WUDFHost: %S closes with devices attached, the stack stays\n", Stack->InstanceId);
        return;
    }

    while (!IsListEmpty(&Stack->Modules))
    {
        Module = CONTAINING_RECORD(RemoveHeadList(&Stack->Modules), HOST_MODULE, Link);
        if (Module->Loaded != NULL)
            HostReleaseModule(Module->Loaded);
        HostFree(Module->ServiceName);
        HostFree(Module);
    }

    if (Stack->Object != NULL)
        Stack->Object->Release();

    HostCloseControlHandles(Stack);

    if (Stack->PdoKey != NULL)
        RegCloseKey(Stack->PdoKey);

    HostFree(Stack->PdoName);
    HostFree(Stack->ControlName);
    HostFree(Stack->InstanceId);
    HostFree(Stack);
}

/**
 * @brief Finds the stack a devnode context names; the caller holds the table lock.
 */
static
PHOST_DEVICE_STACK
HostFindDeviceStackLocked(
    _In_opt_ WUDF_DEVNODE_CONTEXT Context)
{
    PLIST_ENTRY Entry;

    for (Entry = g_DeviceStackTable.m_Head.Flink; Entry != &g_DeviceStackTable.m_Head; Entry = Entry->Flink)
    {
        if ((WUDF_DEVNODE_CONTEXT)CONTAINING_RECORD(Entry, HOST_DEVICE_STACK, Link) == Context)
            return CONTAINING_RECORD(Entry, HOST_DEVICE_STACK, Link);
    }

    return NULL;
}

BOOLEAN
NTAPI
HostIsDeviceStackAdded(
    _In_opt_ WUDF_DEVNODE_CONTEXT Context)
{
    PHOST_DEVICE_STACK Stack;
    BOOLEAN Added = FALSE;

    g_DeviceStackTable.Lock();
    Stack = HostFindDeviceStackLocked(Context);
    if (Stack != NULL)
        Added = Stack->Added;
    g_DeviceStackTable.Unlock();

    return Added;
}

/**
 * @brief Opens the reflector control device once per reference string the reflector handed over.
 * Index 0 is the handle the host sends its control requests on.
 */
static
DWORD
HostOpenControlHandles(
    _Inout_ PHOST_DEVICE_STACK Stack,
    _In_reads_(Count) PCWSTR *References,
    _In_ ULONG Count)
{
    WCHAR Path[MAX_PATH];
    ULONG Index;
    DWORD Error;

    for (Index = 0; Index < Count && Index < RTL_NUMBER_OF(Stack->ControlHandles); Index++)
    {
        if (References[Index] == NULL)
            continue;

        if (FAILED(StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"\\\\.\\%s\\%s", Stack->ControlName, References[Index])))
            return ERROR_FILENAME_EXCED_RANGE;

        Stack->ControlHandles[Index] = CreateFileW(Path,
                                                   GENERIC_READ | GENERIC_WRITE,
                                                   0,
                                                   NULL,
                                                   OPEN_EXISTING,
                                                   FILE_FLAG_OVERLAPPED,
                                                   NULL);
        if (Stack->ControlHandles[Index] == INVALID_HANDLE_VALUE)
        {
            Error = GetLastError();
            HOST_TRACE("WUDFHost: opening control device %S failed (%lu)\n", Path, Error);
            return Error;
        }
    }

    return ERROR_SUCCESS;
}

VOID
NTAPI
HostCloseControlHandles(
    _Inout_ PHOST_DEVICE_STACK Stack)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Stack->ControlHandles); Index++)
    {
        if (Stack->ControlHandles[Index] != INVALID_HANDLE_VALUE)
        {
            CloseHandle(Stack->ControlHandles[Index]);
            Stack->ControlHandles[Index] = INVALID_HANDLE_VALUE;
        }
    }
}

/**
 * @brief Returns the referenced framework view of a stack, or NULL when the context is unknown.
 */
HostStackObject *
NTAPI
HostReferenceStackObject(
    _In_opt_ WUDF_DEVNODE_CONTEXT Context)
{
    PHOST_DEVICE_STACK Stack;
    HostStackObject *Object = NULL;

    g_DeviceStackTable.Lock();
    Stack = HostFindDeviceStackLocked(Context);
    if (Stack != NULL && Stack->Object != NULL)
    {
        Object = Stack->Object;
        Object->AddRef();
    }
    g_DeviceStackTable.Unlock();

    return Object;
}

/* Stacks the reflector never closed go with the host */
VOID
NTAPI
HostFreeDeviceStacks(VOID)
{
    PHOST_DEVICE_STACK Stack;

    if (!g_DeviceStackTable.IsInitialized())
        return;

    g_DeviceStackTable.Lock();
    while (!IsListEmpty(&g_DeviceStackTable.m_Head))
    {
        Stack = CONTAINING_RECORD(RemoveHeadList(&g_DeviceStackTable.m_Head), HOST_DEVICE_STACK, Link);
        HOST_TRACE("WUDFHost: device stack %p for %S was never closed\n", Stack, Stack->PdoName);
        HostFreeDeviceStack(Stack);
    }
    g_DeviceStackTable.Unlock();
}

/**
 * @brief Opens the Device Parameters key of the present device with this PDO name and reads its instance ID.
 */
static
LONG
HostOpenDeviceKey(
    _In_ PCWSTR PdoName,
    _Out_ PHKEY Key,
    _Outptr_opt_ PWSTR *InstanceId)
{
    SP_DEVINFO_DATA Device;
    HDEVINFO Devices;
    DWORD NameCb = (DWORD)((wcslen(PdoName) + 1) * sizeof(WCHAR));
    DWORD ReturnedCb;
    DWORD Index;
    PWSTR Name;
    LONG Error = ERROR_NOT_FOUND;

    *Key = NULL;
    if (InstanceId != NULL)
        *InstanceId = NULL;

    Name = (PWSTR)HostAllocate(NameCb + sizeof(WCHAR));
    if (Name == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Devices = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (Devices == INVALID_HANDLE_VALUE)
    {
        Error = (LONG)GetLastError();
        HostFree(Name);
        return Error;
    }

    ZeroMemory(&Device, sizeof(Device));
    Device.cbSize = sizeof(Device);

    for (Index = 0; SetupDiEnumDeviceInfo(Devices, Index, &Device); Index++)
    {
        ReturnedCb = 0;
        if (!SetupDiGetDeviceRegistryPropertyW(Devices,
                                               &Device,
                                               SPDRP_PHYSICAL_DEVICE_OBJECT_NAME,
                                               NULL,
                                               (PBYTE)Name,
                                               NameCb,
                                               &ReturnedCb))
        {
            continue;
        }

        if (ReturnedCb != NameCb || wcscmp(Name, PdoName) != 0)
            continue;

        *Key = SetupDiOpenDevRegKey(Devices, &Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (*Key == INVALID_HANDLE_VALUE)
        {
            *Key = NULL;
            Error = (LONG)GetLastError();
        }
        else
        {
            Error = ERROR_SUCCESS;
        }

        if (Error == ERROR_SUCCESS && InstanceId != NULL)
        {
            WCHAR Instance[MAX_DEVICE_ID_LEN];

            if (SetupDiGetDeviceInstanceIdW(Devices, &Device, Instance, RTL_NUMBER_OF(Instance), NULL))
                *InstanceId = HostCopyString(Instance);
        }
        break;
    }

    SetupDiDestroyDeviceInfoList(Devices);
    HostFree(Name);
    return Error;
}

/**
 * @brief Adds a driver service and the class extensions it names, extensions after the driver.
 */
static
LONG
HostAddModules(
    _Inout_ PHOST_DEVICE_STACK Stack,
    _In_ PCWSTR ServiceName,
    _In_ ULONG Depth)
{
    WCHAR Path[RTL_NUMBER_OF(HostDriverServicesPath) + HOST_MAX_SERVICE_CCH];
    PWSTR ImagePath = NULL;
    PWSTR Extensions = NULL;
    PWSTR Extension;
    PHOST_MODULE Module;
    DWORD Major = 0;
    DWORD Minor = 0;
    DWORD Type;
    DWORD Cb;
    SIZE_T PathCb;
    HKEY Key;
    LONG Error;

    if (FAILED(StringCchCopyW(Path, RTL_NUMBER_OF(Path), HostDriverServicesPath)) ||
        FAILED(StringCchCatW(Path, RTL_NUMBER_OF(Path), ServiceName)))
    {
        return ERROR_INVALID_PARAMETER;
    }

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: no WUDF service key for %S (%ld)\n", ServiceName, Error);
        return ERROR_BAD_CONFIGURATION;
    }

    Cb = sizeof(Major);
    Error = RegQueryValueExW(Key, L"WdfMajorVersion", NULL, &Type, (PBYTE)&Major, &Cb);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: %S has no WdfMajorVersion (%ld)\n", ServiceName, Error);
        Error = ERROR_BAD_CONFIGURATION;
        goto Exit;
    }

    /* A missing minor version only gets logged */
    Cb = sizeof(Minor);
    Error = RegQueryValueExW(Key, L"WdfMinorVersion", NULL, &Type, (PBYTE)&Minor, &Cb);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: %S has no WdfMinorVersion (%ld)\n", ServiceName, Error);
        Minor = 0;
    }

    Error = HostQueryString(Key, L"ImagePath", REG_SZ, &ImagePath);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: %S has no ImagePath (%ld)\n", ServiceName, Error);
        Error = ERROR_BAD_CONFIGURATION;
        goto Exit;
    }

    PathCb = (wcslen(ImagePath) + 1) * sizeof(WCHAR);
    Module = (PHOST_MODULE)HostAllocate(FIELD_OFFSET(HOST_MODULE, ImagePath) + PathCb);
    if (Module == NULL)
    {
        Error = ERROR_NOT_ENOUGH_MEMORY;
        goto Exit;
    }

    Module->MinorVersion = Minor;
    Module->IsDriver = (Depth == 0);
    Module->ServiceName = HostCopyString(ServiceName);
    if (Module->ServiceName == NULL)
    {
        HostFree(Module);
        Error = ERROR_NOT_ENOUGH_MEMORY;
        goto Exit;
    }
    CopyMemory(Module->ImagePath, ImagePath, PathCb);
    InsertTailList(&Stack->Modules, &Module->Link);
    Stack->ModuleCount += 1;

    if (Major < 2)
        Stack->IsLegacyStack = TRUE;

    /* A class extension that cannot be read costs only its own record */
    if (Depth < HOST_MAX_EXTENSION_DEPTH &&
        HostQueryString(Key, L"WdfExtensions", REG_MULTI_SZ, &Extensions) == ERROR_SUCCESS)
    {
        for (Extension = Extensions; *Extension != UNICODE_NULL; Extension += wcslen(Extension) + 1)
        {
            if (HostAddModules(Stack, Extension, Depth + 1) != ERROR_SUCCESS)
                HOST_TRACE("WUDFHost: class extension %S skipped\n", Extension);
        }
    }

    Error = ERROR_SUCCESS;

Exit:
    HostFree(Extensions);
    HostFree(ImagePath);
    RegCloseKey(Key);
    return Error;
}

/**
 * @brief Reads the DriverList of the device and the WUDF service of each driver.
 */
static
LONG
HostReadStackConfiguration(
    _Inout_ PHOST_DEVICE_STACK Stack)
{
    PWSTR DriverList = NULL;
    PWSTR Service;
    HKEY DeviceKey;
    HKEY WudfKey;
    LONG Error;

    Error = HostOpenDeviceKey(Stack->PdoName, &DeviceKey, &Stack->InstanceId);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: no device key for %S (%ld)\n", Stack->PdoName, Error);
        return Error;
    }

    /* The framework gets the Device Parameters key as the PDO key */
    Stack->PdoKey = DeviceKey;

    Error = RegOpenKeyExW(DeviceKey, L"WUDF", 0, KEY_READ, &WudfKey);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: %S has no WUDF key (%ld)\n", Stack->PdoName, Error);
        return Error;
    }

    Error = HostQueryString(WudfKey, L"DriverList", REG_MULTI_SZ, &DriverList);
    RegCloseKey(WudfKey);
    if (Error != ERROR_SUCCESS || *DriverList == UNICODE_NULL)
    {
        HOST_TRACE("WUDFHost: %S has no DriverList (%ld)\n", Stack->PdoName, Error);
        HostFree(DriverList);
        return ERROR_BAD_CONFIGURATION;
    }

    for (Service = DriverList; *Service != UNICODE_NULL; Service += wcslen(Service) + 1)
    {
        Error = HostAddModules(Stack, Service, 0);
        if (Error != ERROR_SUCCESS)
            break;
    }

    HostFree(DriverList);
    return Error;
}

/**
 * @brief TRUE when the string at Offset ends inside the view.
 */
static
BOOLEAN
HostViewString(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ ULONG Offset,
    _Outptr_result_maybenull_ PCWSTR *String)
{
    SIZE_T Cch;

    *String = NULL;

    if (Request->ViewBase == NULL || Offset >= Request->ViewSize || (Offset % sizeof(WCHAR)) != 0)
        return FALSE;

    Cch = (Request->ViewSize - Offset) / sizeof(WCHAR);
    if (wcsnlen((PCWSTR)((PUCHAR)Request->ViewBase + Offset), Cch) == Cch)
        return FALSE;

    *String = (PCWSTR)((PUCHAR)Request->ViewBase + Offset);
    return TRUE;
}

/*
 * Loads every DriverList driver in order, lowest first, and calls its AddDevice.
 * Class extensions load on demand when a driver binds to them.
 */
static
NTSTATUS
HostLoadStackDrivers(
    _Inout_ PHOST_DEVICE_STACK Stack)
{
    WUDF_DRIVER_LOAD_CONTEXT LoadContext;
    UMDF_VERSION_DATA Version;
    PHOST_MODULE Module;
    PLIST_ENTRY Entry;
    ULONG DriverId = 0;
    NTSTATUS Status = STATUS_SUCCESS;
    HRESULT Result;

    if (Stack->IsLegacyStack)
    {
        HOST_TRACE("WUDFHost: %S needs UMDF 1, which this host does not run\n", Stack->InstanceId);
        return STATUS_NOT_SUPPORTED;
    }

    Result = HostStackObject::Create(Stack, &Stack->Object);
    if (FAILED(Result))
        return STATUS_INSUFFICIENT_RESOURCES;

    ZeroMemory(&LoadContext, sizeof(LoadContext));
    LoadContext.DriverType = WUDF_DRIVER_TYPE_UMDF;
    LoadContext.DeviceStack = Stack->Object;

    for (Entry = Stack->Modules.Flink; Entry != &Stack->Modules; Entry = Entry->Flink)
    {
        Module = CONTAINING_RECORD(Entry, HOST_MODULE, Link);
        if (!Module->IsDriver)
            continue;

        Result = HostLoadDriver(&LoadContext, Module->ImagePath, Module->ServiceName, &Module->Loaded);
        if (FAILED(Result))
        {
            Status = (Result & FACILITY_NT_BIT) ? (NTSTATUS)(Result & ~FACILITY_NT_BIT) : STATUS_DRIVER_UNABLE_TO_LOAD;
            break;
        }

        HostGetModuleVersion(Module->Loaded, &Version);
        Stack->Object->SetMinDriverVersion(&Version);

        Status = HostCallAddDevice(Module->Loaded,
                                   &LoadContext,
                                   Stack->ControlName,
                                   Stack->PdoKey,
                                   Module->ServiceName,
                                   Stack->InstanceId,
                                   DriverId);
        if (!NT_SUCCESS(Status))
            break;

        DriverId++;
    }

    return Status;
}

VOID
HostPortServer::OnCreateDeviceStack(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_CREATE_DEVICE_STACK Body = (PWUDFMESSAGE_CREATE_DEVICE_STACK)Request->Body;
    WUDFMESSAGE_CREATE_DEVICE_STACK_REPLY Reply;
    PHOST_DEVICE_STACK Stack;

    ZeroMemory(&Reply, sizeof(Reply));

    Stack = (PHOST_DEVICE_STACK)HostAllocate(sizeof(*Stack));
    if (Stack == NULL)
    {
        Reply.Header.NtStatus = STATUS_UNSUCCESSFUL;
        HOST_TRACE("WUDFHost: CREATE_DEVICE_STACK out of memory\n");
        goto Exit;
    }

    InitializeListHead(&Stack->Modules);
    Stack->ControlHandles[0] = INVALID_HANDLE_VALUE;
    Stack->ControlHandles[1] = INVALID_HANDLE_VALUE;
    Stack->DebugModeFlags = Body->DebugModeFlags;
    Stack->IsLegacyStack = Body->IsLegacyStack;
    Stack->MarshallersNeeded = Body->MarshallersNeeded;
    g_DeviceStackTable.Insert(&Stack->Link);

    Reply.Header.NtStatus = STATUS_SUCCESS;
    Reply.DevnodeContext = (WUDF_DEVNODE_CONTEXT)Stack;

    HOST_TRACE("WUDFHost: CREATE_DEVICE_STACK %p, debug 0x%lx, legacy %u, marshallers %u\n",
               Stack,
               Body->DebugModeFlags,
               Body->IsLegacyStack,
               Body->MarshallersNeeded);

Exit:
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/*
 * The view holds the PDO name, the control device name and the reference strings.
 * The drivers load and add their devices, then the module records go back through the same view.
 */
VOID
HostPortServer::OnAddDevice(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_ADD_DEVICE Body = (PWUDFMESSAGE_ADD_DEVICE)Request->Body;
    WUDFMESSAGE_ADD_DEVICE_REPLY Reply;
    PHOST_DEVICE_STACK Stack;
    PHOST_MODULE Module;
    PLIST_ENTRY Entry;
    PCWSTR PdoName;
    PCWSTR ControlName;
    PCWSTR References[RTL_NUMBER_OF(Body->InternalReferenceStringValid)] = { NULL };
    IWudfDevice *Top;
    UMINT::WDF_DEVICE_IO_BUFFER_RETRIEVAL Retrieval = UMINT::WdfDeviceIoBufferRetrievalDeferred;
    UMINT::WDF_DEVICE_IO_TYPE ReadWrite = UMINT::WdfDeviceIoDirect;
    UMINT::WDF_DEVICE_IO_TYPE Ioctl = UMINT::WdfDeviceIoDirect;
    NTSTATUS Status;
    SIZE_T Consumed = 0;
    BOOLEAN Fits = TRUE;
    ULONG Index;
    LONG Error;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = STATUS_UNSUCCESSFUL;

    if (!HostViewString(Request, Body->PdoNameOffset, &PdoName) ||
        !HostViewString(Request, Body->AttachDeviceNameOffset, &ControlName))
    {
        HOST_TRACE("WUDFHost: ADD_DEVICE without usable names\n");
        goto Exit;
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Body->InternalReferenceStringValid); Index++)
    {
        if (Body->InternalReferenceStringValid[Index] &&
            !HostViewString(Request, Body->InternalReferenceStringOffset[Index], &References[Index]))
        {
            HOST_TRACE("WUDFHost: ADD_DEVICE reference string %lu is cut\n", Index);
            goto Exit;
        }
    }

    g_DeviceStackTable.Lock();
    Stack = HostFindDeviceStackLocked(Body->DevnodeContext);
    if (Stack != NULL && (Stack->Added || Stack->PdoName != NULL))
        Stack = NULL;

    if (Stack != NULL)
    {
        Stack->PdoName = HostCopyString(PdoName);
        Stack->ControlName = HostCopyString(ControlName);
        Stack->KernelDevice = Body->DeviceObjectPointer;
    }
    g_DeviceStackTable.Unlock();

    if (Stack == NULL)
    {
        HOST_TRACE("WUDFHost: ADD_DEVICE for unknown stack %p\n", Body->DevnodeContext);
        goto Exit;
    }

    if (Stack->PdoName == NULL || Stack->ControlName == NULL)
        goto Exit;

    HOST_TRACE("WUDFHost: ADD_DEVICE %S, control device %S\n", Stack->PdoName, Stack->ControlName);

    Error = HostReadStackConfiguration(Stack);
    if (Error != ERROR_SUCCESS)
    {
        HOST_TRACE("WUDFHost: no driver configuration for %S (%ld)\n", Stack->PdoName, Error);
        goto Exit;
    }

    /* Drivers may register device interfaces while they add their devices */
    Error = HostOpenControlHandles(Stack, References, RTL_NUMBER_OF(References));
    if (Error != ERROR_SUCCESS)
    {
        Reply.Header.NtStatus = STATUS_UNSUCCESSFUL;
        goto Exit;
    }

    Status = HostLoadStackDrivers(Stack);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: drivers of %S did not start (0x%lx)\n", Stack->InstanceId, Status);
        Reply.Header.NtStatus = Status;
        goto Exit;
    }

    /* The top driver picks how the reflector hands over buffers */
    Top = Stack->Object->GetTopDevice();
    if (Top != NULL && Top->GetMessageDispatch() != NULL)
        Top->GetMessageDispatch()->GetPreferredTransferMode(&Retrieval, &ReadWrite, &Ioctl);

    /* The records overwrite the names the reflector sent */
    ZeroMemory(Request->ViewBase, Request->ViewSize);
    for (Entry = Stack->Modules.Flink; Entry != &Stack->Modules; Entry = Entry->Flink)
    {
        Module = CONTAINING_RECORD(Entry, HOST_MODULE, Link);
        Fits = WudfAppendModuleRecord((PUCHAR)Request->ViewBase,
                                      Request->ViewSize,
                                      &Consumed,
                                      Module->ImagePath,
                                      Module->MinorVersion);
        if (!Fits)
            break;
    }

    Reply.Header.NtStatus = STATUS_SUCCESS;
    Reply.DeferBufferRetrieval = (Retrieval != UMINT::WdfDeviceIoBufferRetrievalCopyImmediately);
    Reply.DirectIoForReadWrite = (ReadWrite == UMINT::WdfDeviceIoDirect);
    Reply.DirectIoForIoctl = (Ioctl == UMINT::WdfDeviceIoDirect);
    Reply.LoadedModuleCount = Stack->ModuleCount;
    Reply.BufferBytesConsumed = Fits ? (ULONG)Consumed : 0;

    Stack->Added = TRUE;

    HOST_TRACE("WUDFHost: %S has %lu modules, %lu record bytes\n",
               Stack->PdoName,
               Stack->ModuleCount,
               Reply.BufferBytesConsumed);

Exit:
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

VOID
HostPortServer::OnCloseDeviceStack(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_CLOSE_DEVICE_STACK Body = (PWUDFMESSAGE_CLOSE_DEVICE_STACK)Request->Body;
    WUDFMESSAGE_CLOSE_DEVICE_STACK_REPLY Reply;
    PHOST_DEVICE_STACK Stack;

    g_DeviceStackTable.Lock();
    Stack = HostFindDeviceStackLocked(Body->DevnodeContext);
    if (Stack != NULL)
        RemoveEntryList(&Stack->Link);
    g_DeviceStackTable.Unlock();

    if (Stack != NULL)
    {
        HOST_TRACE("WUDFHost: CLOSE_DEVICE_STACK %p for %S\n", Stack, Stack->PdoName);
        HostFreeDeviceStack(Stack);
    }
    else
    {
        HOST_TRACE("WUDFHost: CLOSE_DEVICE_STACK for unknown stack %p\n", Body->DevnodeContext);
    }

    Reply.Header.NtStatus = STATUS_SUCCESS;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/* USB idle, remote interfaces, target notifications, QUERY_ID, WMI power data and PoFx (D5) */
VOID
HostPortServer::OnDeviceNotification(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}
