/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry and the KMDF class library clients bind to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

#define WX_CONTROL_DEVICE_ATTEMPTS          100

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_UNLOAD WxEvtDriverUnload;

DECLARE_CONST_UNICODE_STRING(WxKernelOnlySddl, L"D:P");

WDFDRIVER WxDriver;

static WIFIFUNC WxExportTable[WX_FUNCTION_COUNT];
static WDFDEVICE WxControlDevice;
static WCHAR WxControlDeviceNameBuffer[32];
static UNICODE_STRING WxControlDeviceName;

/* The bind block a client passes when it was built to run on an older framework than it targets */
typedef struct _WX_CLASS_BIND_INFO_EX
{
    WDF_CLASS_BIND_INFO Base;
    PULONG MinimumVersionRequired;
    PBOOLEAN ClientVersionHigherThanFramework;
    PULONG FunctionCount;
    PULONG StructureCount;
    WDF_STRUCT_INFO *Structures;
} WX_CLASS_BIND_INFO_EX, *PWX_CLASS_BIND_INFO_EX;

static
NTSTATUS
NTAPI
WxOnClassLoad(VOID)
{
    WxBuildExportTable(WxExportTable);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
WxOnClassUnload(VOID)
{
}

/* Works out how many table entries the client gets, or fails a bind it cannot have */
static
NTSTATUS
WxNegotiateBind(
    _Inout_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _Out_ PULONG Count)
{
    PWX_CLASS_BIND_INFO_EX Extended = (PWX_CLASS_BIND_INFO_EX)ClassBindInfo;
    ULONG Minor = ClassBindInfo->Version.Minor;
    ULONG Minimum;

    *Count = 0;

    if (ClassBindInfo->Version.Major != WX_VERSION_MAJOR)
        return STATUS_INVALID_PARAMETER;

    if (ClassBindInfo->Size == sizeof(WDF_CLASS_BIND_INFO))
    {
        if (Minor > WX_VERSION_MINOR)
            return STATUS_INVALID_PARAMETER;
    }
    else if (ClassBindInfo->Size == sizeof(WX_CLASS_BIND_INFO_EX))
    {
        Minimum = *Extended->MinimumVersionRequired;
        if (Minimum > Minor || Minimum > WX_VERSION_MINOR)
            return STATUS_INVALID_PARAMETER;

        *Extended->ClientVersionHigherThanFramework = (Minor > WX_VERSION_MINOR);
        if (Minor > WX_VERSION_MINOR)
        {
            /* The client trims itself down to what this framework has */
            if (*Extended->StructureCount < WX_STRUCTURE_COUNT ||
                ClassBindInfo->FunctionTableCount < WX_FUNCTION_COUNT)
            {
                return STATUS_INVALID_PARAMETER;
            }

            RtlZeroMemory(ClassBindInfo->FunctionTable,
                          ClassBindInfo->FunctionTableCount * sizeof(WIFIFUNC));
            ClassBindInfo->FunctionTableCount = WX_FUNCTION_COUNT;
            *Extended->FunctionCount = WX_FUNCTION_COUNT;
            *Extended->Structures = (WDF_STRUCT_INFO)WxStructureSizes;
            *Extended->StructureCount = WX_STRUCTURE_COUNT;
        }
        else if (*Extended->StructureCount > WX_STRUCTURE_COUNT)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }
    else
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (ClassBindInfo->FunctionTableCount > WX_FUNCTION_COUNT)
        return STATUS_INVALID_PARAMETER;

    *Count = ClassBindInfo->FunctionTableCount;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WxOnClientBind(
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _In_ PWDF_COMPONENT_GLOBALS ComponentGlobals)
{
    PWIFI_DRIVER_GLOBALS *ClientGlobals = (PWIFI_DRIVER_GLOBALS *)ClassBindInfo->ClassBindInfo;
    PWX_CLIENT Client;
    NTSTATUS Status;
    ULONG Count;

    Status = WxNegotiateBind(ClassBindInfo, &Count);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Client wants WiFiCx %lu.%lu with %lu slots, bind size %lu\n",
                ClassBindInfo->Version.Major,
                ClassBindInfo->Version.Minor,
                ClassBindInfo->FunctionTableCount,
                ClassBindInfo->Size);
        return Status;
    }

    RtlCopyMemory(ClassBindInfo->FunctionTable, WxExportTable, Count * sizeof(WIFIFUNC));

    Client = ExAllocatePoolZero(NonPagedPool, sizeof(*Client), WX_TAG);
    if (!Client)
        return STATUS_INSUFFICIENT_RESOURCES;

    Client->Signature = WX_CLIENT_SIGNATURE;
    Client->BoundVersion = ClassBindInfo->Version;
    Client->Version = WX_VERSION(ClassBindInfo->Version.Major, ClassBindInfo->Version.Minor);
    Client->ComponentGlobals = ComponentGlobals;
    *ClientGlobals = &Client->Public;

    DPRINT1("Bound a WiFiCx %lu.%lu client, %lu functions\n",
            ClassBindInfo->Version.Major, ClassBindInfo->Version.Minor, Count);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
WxOnClientUnbind(
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _In_ PWDF_COMPONENT_GLOBALS ComponentGlobals)
{
    PWIFI_DRIVER_GLOBALS *ClientGlobals = (PWIFI_DRIVER_GLOBALS *)ClassBindInfo->ClassBindInfo;

    UNREFERENCED_PARAMETER(ComponentGlobals);

    if (!ClientGlobals || !*ClientGlobals)
        return;

    ExFreePoolWithTag(CONTAINING_RECORD(*ClientGlobals, WX_CLIENT, Public), WX_TAG);
    *ClientGlobals = NULL;
}

static WDF_CLASS_LIBRARY_INFO WxClassLibraryInfo =
{
    sizeof(WxClassLibraryInfo),
    { WX_VERSION_MAJOR, WX_VERSION_MINOR, 0 },
    WxOnClassLoad,
    WxOnClassUnload,
    WxOnClientBind,
    WxOnClientUnbind
};

static
NTSTATUS
WxCreateControlDevice(
    _In_ WDFDRIVER Driver)
{
    PWDFDEVICE_INIT DeviceInit;
    NTSTATUS Status = STATUS_OBJECT_NAME_COLLISION;
    ULONG Index;

    DeviceInit = WdfControlDeviceInitAllocate(Driver, &WxKernelOnlySddl);
    if (!DeviceInit)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitEmptyUnicodeString(&WxControlDeviceName,
                              WxControlDeviceNameBuffer,
                              sizeof(WxControlDeviceNameBuffer));

    /* Another instance may hold a name already */
    for (Index = 0; Index < WX_CONTROL_DEVICE_ATTEMPTS && Status == STATUS_OBJECT_NAME_COLLISION; Index++)
    {
        Status = RtlUnicodeStringPrintf(&WxControlDeviceName, L"\\Device\\wificx%lu", Index);
        if (!NT_SUCCESS(Status))
            break;

        Status = WdfDeviceInitAssignName(DeviceInit, &WxControlDeviceName);
        if (!NT_SUCCESS(Status))
            break;

        Status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &WxControlDevice);
    }

    if (!NT_SUCCESS(Status))
    {
        if (DeviceInit)
            WdfDeviceInitFree(DeviceInit);
        return Status;
    }

    WdfControlFinishInitializing(WxControlDevice);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
WxEvtDriverUnload(
    _In_ WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);

    if (WxControlDevice)
    {
        WdfObjectDelete(WxControlDevice);
        WxControlDevice = NULL;
    }
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NET_DRIVER_EXTENSION_CONFIG ExtensionConfig;
    WDF_DRIVER_CONFIG Config;
    NTSTATUS Status;

    WDF_DRIVER_CONFIG_INIT(&Config, WDF_NO_EVENT_CALLBACK);
    Config.DriverInitFlags |= WdfDriverInitNonPnpDriver;
    Config.EvtDriverUnload = WxEvtDriverUnload;

    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, &WxDriver);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The client's adapters are created through this driver's NDIS registration */
    NET_DRIVER_EXTENSION_CONFIG_INIT(&ExtensionConfig);
    ExtensionConfig.AllowNetAdapterCreation = TRUE;
    Status = WX_NETCX(PFN_WX_NET_DRIVER_EXTENSION_INITIALIZE, NetDriverExtensionInitialize)(
        NetDriverGlobals, WxDriver, &ExtensionConfig);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NetDriverExtensionInitialize failed 0x%lx\n", Status);
        return Status;
    }

    Status = WxCreateControlDevice(WxDriver);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Cannot create the control device 0x%lx\n", Status);
        return Status;
    }

    Status = WdfRegisterClassLibrary(&WxClassLibraryInfo, RegistryPath, &WxControlDeviceName);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WdfRegisterClassLibrary failed 0x%lx\n", Status);
        WdfObjectDelete(WxControlDevice);
        WxControlDevice = NULL;
    }

    return Status;
}
