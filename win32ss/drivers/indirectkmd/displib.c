/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Display-only miniport registration with dxgkrnl
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "indirectkmd.h"
#include <rddm/rddm_private.h>

#define NDEBUG
#include <debug.h>

#define IKMD_DXGKRNL_LOAD_RETRIES       10
#define IKMD_DXGKRNL_RETRY_DELAY        (-50000LL)

typedef
NTSTATUS
(NTAPI *PIKMD_KMDDOD_INITIALIZE)(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath,
    _In_ PKMDDOD_INITIALIZATION_DATA InitData);

static PDXGKDDI_START_DEVICE IkmdMiniportStartDevice;

static CONST WCHAR IkmdDxgkrnlService[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";

static
BOOLEAN
IkmdIsKnownDodVersion(
    _In_ ULONG Version)
{
    switch (Version)
    {
        case 0x1052:
        case 0x1053:
        case 0x2005:
        case 0x300E:
        case 0x4002:
        case 0x4003:
        case 0x5023:
        case 0x6003:
        case 0x6010:
        case 0x6011:
        case 0x700A:
        case 0x8001:
        case 0x9006:
        case 0xA00B:
        case 0xB004:
        case 0xC004:
        case 0xD001:
        case 0xE003:
        case 0xF003:
        case 0x10004:
            return TRUE;

        default:
            return Version >= IKMD_INIT_VERSION;
    }
}

static
VOID
IkmdUnloadDxgkrnl(VOID)
{
    UNICODE_STRING Service;

    RtlInitUnicodeString(&Service, IkmdDxgkrnlService);
    ZwUnloadDriver(&Service);
}

/* Loads dxgkrnl if needed and opens its control device */
static
NTSTATUS
IkmdLoadDxgkrnl(
    _Out_ PFILE_OBJECT *FileObject,
    _Out_ PDEVICE_OBJECT *DeviceObject)
{
    UNICODE_STRING Service;
    UNICODE_STRING DeviceName;
    LARGE_INTEGER Delay;
    NTSTATUS LoadStatus;
    NTSTATUS Status;
    ULONG Retries;

    *FileObject = NULL;
    *DeviceObject = NULL;

    RtlInitUnicodeString(&Service, IkmdDxgkrnlService);
    LoadStatus = ZwLoadDriver(&Service);
    if (!NT_SUCCESS(LoadStatus) && LoadStatus != STATUS_IMAGE_ALREADY_LOADED)
        return LoadStatus;

    RtlInitUnicodeString(&DeviceName, L"\\Device\\DxgKrnl");

    /* An already loaded dxgkrnl may still be creating its device */
    for (Retries = IKMD_DXGKRNL_LOAD_RETRIES; Retries; Retries--)
    {
        Status = IoGetDeviceObjectPointer(&DeviceName,
                                          GENERIC_READ | GENERIC_WRITE,
                                          FileObject,
                                          DeviceObject);
        if (NT_SUCCESS(Status) || LoadStatus != STATUS_IMAGE_ALREADY_LOADED)
            break;

        Delay.QuadPart = IKMD_DXGKRNL_RETRY_DELAY;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }

    if (!NT_SUCCESS(Status))
    {
        if (LoadStatus != STATUS_IMAGE_ALREADY_LOADED)
            IkmdUnloadDxgkrnl();
        return Status;
    }

    return (LoadStatus == STATUS_IMAGE_ALREADY_LOADED) ? STATUS_IMAGE_ALREADY_LOADED : Status;
}

/* Asks dxgkrnl for its display-only initialization routine */
static
NTSTATUS
IkmdQueryDodInitialize(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PIKMD_KMDDOD_INITIALIZE *Initialize)
{
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    *Initialize = NULL;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildDeviceIoControlRequest(IOCTL_VIDEO_DDI_FUNC_REGISTER_KMDDOD,
                                        DeviceObject,
                                        NULL,
                                        0,
                                        Initialize,
                                        sizeof(*Initialize),
                                        TRUE,
                                        &Event,
                                        &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        Status = KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = IoStatus.Status;
    }

    return Status;
}

static
NTSTATUS
APIENTRY
IkmdStartDeviceThunk(
    _In_ CONST PVOID MiniportDeviceContext,
    _In_ PDXGK_START_INFO DxgkStartInfo,
    _In_ PDXGKRNL_INTERFACE DxgkInterface,
    _Out_ PULONG NumberOfVideoPresentSources,
    _Out_ PULONG NumberOfChildren)
{
    return IkmdMiniportStartDevice(MiniportDeviceContext,
                                   DxgkStartInfo,
                                   DxgkInterface,
                                   NumberOfVideoPresentSources,
                                   NumberOfChildren);
}

NTSTATUS
NTAPI
IkmdInitializeDisplayOnlyDriver(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath,
    _Inout_ PKMDDOD_INITIALIZATION_DATA InitData)
{
    PIKMD_KMDDOD_INITIALIZE Initialize = NULL;
    PFILE_OBJECT FileObject = NULL;
    PDEVICE_OBJECT DeviceObject = NULL;
    BOOLEAN Loaded = FALSE;
    NTSTATUS Status;

    if (!DriverObject || !RegistryPath || !InitData)
        return STATUS_INVALID_PARAMETER;

    if (!IkmdIsKnownDodVersion(InitData->Version))
        return STATUS_REVISION_MISMATCH;

    Status = IkmdLoadDxgkrnl(&FileObject, &DeviceObject);
    if (NT_SUCCESS(Status) || Status == STATUS_IMAGE_ALREADY_LOADED)
    {
        Loaded = (Status != STATUS_IMAGE_ALREADY_LOADED);
        Status = IkmdQueryDodInitialize(DeviceObject, &Initialize);
    }

    if (FileObject)
        ObDereferenceObject(FileObject);

    if (!NT_SUCCESS(Status))
    {
        if (Loaded)
            IkmdUnloadDxgkrnl();
        return Status;
    }

    /* Keep our own start routine in front of the miniport's */
    IkmdMiniportStartDevice = InitData->DxgkDdiStartDevice;
    InitData->DxgkDdiStartDevice = IkmdStartDeviceThunk;

    return Initialize(DriverObject, RegistryPath, InitData);
}
