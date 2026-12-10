/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Function device the reflector attaches to each UMDF device
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* Access the reflector asks for on the device's hardware key */
#define RD_DEVICE_KEY_ACCESS (KEY_QUERY_VALUE | KEY_SET_VALUE)

ReflectorFdo::ReflectorFdo(
    _In_ ReflectorDriver *Driver,
    _In_ PDEVICE_OBJECT Pdo,
    _In_ PCWSTR PdoName) :
    ReflectorDevice(Driver, PdoName, NULL, Pdo->DeviceType),
    m_DebugModeFlags(0),
    m_Pdo(Pdo),
    m_Miniport(NULL),
    m_RundownWorkItem(NULL),
    m_SharedStatus(STATUS_UNSUCCESSFUL),
    m_KernelModeClientPolicy(RD_KERNEL_CLIENTS_REJECT),
    m_MethodNeitherIoctls(FALSE),
    m_CloseProcess(NULL),
    m_Process(NULL),
    m_OpenProcessStatus(STATUS_SUCCESS),
    m_IsCompanion(FALSE),
    m_KernelServiceName(NULL),
    m_HasProblem(FALSE)
{
    NTSTATUS Status = m_Status;
    ULONG Flags;

    InitializeListHead(&m_Link);
    RtlZeroMemory(&m_HostProblem, sizeof(m_HostProblem));
    m_IsCompanion = Driver->IsCompanion();

    if (!NT_SUCCESS(Status))
        return;

    Status = LoadDeviceSettings();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Device settings for %S unreadable (0x%lx)\n", m_Name, Status);
        goto Exit;
    }

    m_RundownWorkItem = IoAllocateWorkItem(m_DeviceObject);
    if (m_RundownWorkItem == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    if (Driver->IsManagerConnected())
    {
        m_SharedStatus = Driver->PrepareSharedResources();
        if (!NT_SUCCESS(m_SharedStatus))
        {
            Status = m_SharedStatus;
            goto Exit;
        }
    }
    else
    {
        m_SharedStatus = STATUS_OBJECT_NAME_NOT_FOUND;
    }

    m_LowerDevice = IoAttachDeviceToDeviceStack(m_DeviceObject, Pdo);
    if (m_LowerDevice == NULL)
    {
        DPRINT1("WUDFRd: Attaching to PDO %p failed\n", Pdo);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    m_DeviceObject->Flags |= m_LowerDevice->Flags;
    m_DeviceObject->Characteristics = m_LowerDevice->Characteristics;
    m_DeviceObject->AlignmentRequirement = m_LowerDevice->AlignmentRequirement;

    /* Kernel clients get a real buffering method, user clients get the raw buffers */
    Flags = m_DeviceObject->Flags;
    if (m_KernelModeClientPolicy == RD_KERNEL_CLIENTS_ALLOW)
    {
        if (!(Flags & (DO_BUFFERED_IO | DO_DIRECT_IO)))
            Flags |= DO_DIRECT_IO;
    }
    else
    {
        Flags &= ~(DO_BUFFERED_IO | DO_DIRECT_IO);
    }

    if (Flags & DO_POWER_INRUSH)
    {
        m_DeviceObject->Flags = Flags;
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Flags |= DO_POWER_PAGABLE;
    if (m_KernelModeClientPolicy != RD_KERNEL_CLIENTS_ALLOW)
    {
        Flags |= DO_FORCE_NEITHER_IO;
        m_MethodNeitherIoctls = TRUE;
    }

    m_DeviceObject->Flags = Flags & ~DO_DEVICE_INITIALIZING;

Exit:
    m_Status = Status;
}

ReflectorFdo::~ReflectorFdo()
{
    CloseHostProcess(FALSE);

    if (m_Miniport != NULL)
    {
        WdfObjectDelete(m_Miniport);
        m_Miniport = NULL;
    }

    if (m_LowerDevice != NULL)
        IoDetachDevice(m_LowerDevice);

    if (NT_SUCCESS(m_SharedStatus))
        m_Driver->UnprepareSharedResources();

    if (m_RundownWorkItem != NULL)
        IoFreeWorkItem(m_RundownWorkItem);
}

/* Reads the WUDF subkey of the device's hardware key */
NTSTATUS
ReflectorFdo::LoadDeviceSettings(VOID)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;
    HANDLE DeviceKey = NULL;
    HANDLE WudfKey = NULL;
    BOOLEAN HavePolicy = FALSE;
    ULONG Value;
    NTSTATUS Status;

    Status = IoOpenDeviceRegistryKey(m_Pdo, PLUGPLAY_REGKEY_DEVICE, RD_DEVICE_KEY_ACCESS, &DeviceKey);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&Name, L"WUDF");
    InitializeObjectAttributes(&ObjectAttributes,
                               &Name,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               DeviceKey,
                               NULL);

    Status = ZwOpenKey(&WudfKey, RD_DEVICE_KEY_ACCESS, &ObjectAttributes);
    ZwClose(DeviceKey);
    if (!NT_SUCCESS(Status))
        return Status;

    if (RdReadDword(WudfKey, L"KernelModeClientPolicy", &Value))
    {
        HavePolicy = TRUE;
        if ((LONG)Value < RD_KERNEL_CLIENTS_LIMIT)
            m_KernelModeClientPolicy = Value;
        else
            DPRINT1("WUDFRd: Ignoring KernelModeClientPolicy %lu\n", Value);
    }

    /* The older UpperDriverOK value only counts when the policy is absent */
    if (RdReadDword(WudfKey, L"UpperDriverOK", &Value) && !HavePolicy)
        m_KernelModeClientPolicy = (Value != 0) ? RD_KERNEL_CLIENTS_ALLOW : RD_KERNEL_CLIENTS_REJECT;

    ZwClose(WudfKey);
    return STATUS_SUCCESS;
}

/* Creates the WDF miniport device that shadows this FDO */
NTSTATUS
ReflectorFdo::CreateMiniport(VOID)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    PRD_FDO_CONTEXT Context;
    NTSTATUS Status;

    /* The cleanup callback that frees USB state arrives with the USB package */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, RD_FDO_CONTEXT);

    Status = WdfDeviceMiniportCreate(WdfGetDriver(),
                                     &Attributes,
                                     m_DeviceObject,
                                     m_LowerDevice,
                                     m_Pdo,
                                     &m_Miniport);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: WdfDeviceMiniportCreate failed (0x%lx)\n", Status);
        m_Miniport = NULL;
        return Status;
    }

    Context = RdGetFdoContext(m_Miniport);
    Context->Fdo = this;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = m_Miniport;

    Status = WdfWaitLockCreate(&Attributes, &Context->Lock);
    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: WdfWaitLockCreate failed (0x%lx)\n", Status);

    return Status;
}

NTSTATUS
ReflectorFdo::OnPnp(
    _In_ PIRP Irp)
{
    PDEVICE_OBJECT Lower = m_LowerDevice;
    NTSTATUS Status;

    if (IoGetCurrentIrpStackLocation(Irp)->MinorFunction != IRP_MN_REMOVE_DEVICE)
        return ForwardOrComplete(Irp);

    /* CLOSE_DEVICE_STACK goes ahead of this once the host owns a stack */
    CloseHostProcess(FALSE);
    m_Driver->RemoveFdo(this);
    ReleaseRemoveLock(Irp, IRP_MJ_PNP);
    MarkForDelete();

    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Lower, Irp);

    delete this;
    return Status;
}

NTSTATUS
NTAPI
RdAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    ReflectorDriver *Driver;
    ReflectorFdo *Fdo = NULL;
    BOOLEAN Existing = FALSE;
    PWSTR PdoName = NULL;
    ULONG NameCb = 0;
    NTSTATUS Status;

    /* Size the PDO name first; the device stack is keyed on it */
    Status = IoGetDeviceProperty(PhysicalDeviceObject,
                                 DevicePropertyPhysicalDeviceObjectName,
                                 0,
                                 NULL,
                                 &NameCb);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_INTERNAL_ERROR;

        DPRINT1("WUDFRd: PDO name query failed (0x%lx)\n", Status);
        return Status;
    }

    PdoName = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED, NameCb & ~(ULONG)1, RD_POOL_TAG);
    if (PdoName == NULL)
        return STATUS_NO_MEMORY;

    Status = IoGetDeviceProperty(PhysicalDeviceObject,
                                 DevicePropertyPhysicalDeviceObjectName,
                                 NameCb,
                                 PdoName,
                                 &NameCb);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Driver = ReflectorDriver::FromDriverObject(DriverObject);

    Driver->LockFdoList();
    if (Driver->FindFdoLocked(PdoName) != NULL)
    {
        Existing = TRUE;
    }
    else
    {
        Fdo = new ReflectorFdo(Driver, PhysicalDeviceObject, PdoName);
        if (Fdo != NULL && !NT_SUCCESS(Fdo->Status()))
        {
            DPRINT1("WUDFRd: FDO for %S failed (0x%lx)\n", PdoName, Fdo->Status());
            Fdo->MarkForDelete();
            delete Fdo;
            Fdo = NULL;
        }

        if (Fdo != NULL)
            Driver->InsertFdoLocked(Fdo);
    }
    Driver->UnlockFdoList();

    if (Existing)
    {
        DPRINT1("WUDFRd: PDO %p already has a reflector FDO\n", PhysicalDeviceObject);
        Status = STATUS_DEVICE_ALREADY_ATTACHED;
        goto Exit;
    }

    if (Fdo == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    Status = Fdo->CreateMiniport();
    if (!NT_SUCCESS(Status))
    {
        Driver->RemoveFdo(Fdo);
        Fdo->MarkForDelete();
        delete Fdo;
        goto Exit;
    }

    DPRINT1("WUDFRd: Reflector FDO %p attached to %S\n", Fdo->DeviceObject(), PdoName);

    Status = Fdo->OpenHostProcess();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: No host for %S (0x%lx)\n", PdoName, Status);
        Fdo->CloseHostProcess(TRUE);
        Driver->RemoveFdo(Fdo);
        Fdo->MarkForDelete();
        delete Fdo;
        goto Exit;
    }

Exit:
    ExFreePoolWithTag(PdoName, RD_POOL_TAG);
    return Status;
}
