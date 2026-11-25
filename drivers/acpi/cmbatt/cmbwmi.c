/*
 * PROJECT:         ReactOS ACPI-Compliant Control Method Battery
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            boot/drivers/bus/acpi/cmbatt/cmbwmi.c
 * PURPOSE:         WMI Interface
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include "cmbatt.h"

#include <wmistr.h>

#include <debug.h>

/* GLOBALS ********************************************************************/

WMIGUIDREGINFO CmBattWmiGuidList[1] =
{
    {&GUID_POWER_DEVICE_WAKE_ENABLE, 1, 0}
};

/* FUNCTIONS ******************************************************************/

PCHAR
NTAPI
WMIMinorFunctionString(IN UCHAR MinorFunction)
{
    switch (MinorFunction)
    {
        case IRP_MN_CHANGE_SINGLE_INSTANCE:
            return "IRP_MN_CHANGE_SINGLE_INSTANCE";
        case IRP_MN_CHANGE_SINGLE_ITEM:
            return "IRP_MN_CHANGE_SINGLE_ITEM";
        case IRP_MN_DISABLE_COLLECTION:
            return "IRP_MN_DISABLE_COLLECTION";
        case IRP_MN_DISABLE_EVENTS:
            return "IRP_MN_DISABLE_EVENTS";
        case IRP_MN_ENABLE_COLLECTION:
            return "IRP_MN_ENABLE_COLLECTION";
        case IRP_MN_ENABLE_EVENTS:
            return "IRP_MN_ENABLE_EVENTS";
        case IRP_MN_EXECUTE_METHOD:
            return "IRP_MN_EXECUTE_METHOD";
        case IRP_MN_QUERY_ALL_DATA:
            return "IRP_MN_QUERY_ALL_DATA";
        case IRP_MN_QUERY_SINGLE_INSTANCE:
            return "IRP_MN_QUERY_SINGLE_INSTANCE";
        case IRP_MN_REGINFO:
            return "IRP_MN_REGINFO";
        default:
            return "IRP_MN_?????";
    }
}

/**
 * @brief
 * Keeps the wake setting where CmBattCreateFdo reads it back from.
 */
static
VOID
NTAPI
CmBattSaveWaitWake(
    _In_ PCMBATT_DEVICE_EXTENSION DeviceExtension)
{
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"WaitWakeEnabled");
    HANDLE KeyHandle;
    ULONG Value;
    NTSTATUS Status;

    Status = IoOpenDeviceRegistryKey(DeviceExtension->PdoDeviceObject,
                                     PLUGPLAY_REGKEY_DEVICE,
                                     KEY_SET_VALUE,
                                     &KeyHandle);
    if (!NT_SUCCESS(Status))
        return;

    Value = DeviceExtension->WaitWakeEnable ? 1 : 0;
    ZwSetValueKey(KeyHandle, &ValueName, 0, REG_DWORD, &Value, sizeof(Value));
    ZwClose(KeyHandle);
}

/**
 * @brief
 * Turns device wake on or off, arming or cancelling the wait wake IRP to match.
 */
static
NTSTATUS
NTAPI
CmBattSetWaitWake(
    _In_ PCMBATT_DEVICE_EXTENSION DeviceExtension,
    _In_ BOOLEAN Enable)
{
    if (Enable && DeviceExtension->PowerState.SystemState == PowerSystemUnspecified)
        return STATUS_NOT_SUPPORTED;

    DeviceExtension->WaitWakeEnable = Enable;
    CmBattSaveWaitWake(DeviceExtension);

    if (Enable && !DeviceExtension->PowerIrp)
    {
        PoRequestPowerIrp(DeviceExtension->DeviceObject,
                          IRP_MN_WAIT_WAKE,
                          DeviceExtension->PowerState,
                          CmBattWaitWakeLoop,
                          NULL,
                          &DeviceExtension->PowerIrp);
    }
    else if (!Enable && DeviceExtension->PowerIrp)
    {
        IoCancelIrp(DeviceExtension->PowerIrp);
        DeviceExtension->PowerIrp = NULL;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
CmBattQueryWmiRegInfo(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PULONG RegFlags,
    _Out_ PUNICODE_STRING InstanceName,
    _Out_ PUNICODE_STRING *RegistryPath,
    _Out_ PUNICODE_STRING MofResourceName,
    _Out_ PDEVICE_OBJECT *Pdo)
{
    PCMBATT_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(InstanceName);
    UNREFERENCED_PARAMETER(MofResourceName);
    PAGED_CODE();

    /* Instances are named after the PDO, and the wake block is a standard one with no MOF */
    *RegFlags = WMIREG_FLAG_INSTANCE_PDO;
    *RegistryPath = &GlobalRegistryPath;
    *Pdo = DeviceExtension->PdoDeviceObject;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
CmBattQueryWmiDataBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG InstanceCount,
    _Inout_ PULONG InstanceLengthArray,
    _In_ ULONG BufferAvail,
    _Out_ PUCHAR Buffer)
{
    PCMBATT_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    ULONG Size = 0;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(InstanceCount);
    PAGED_CODE();

    if (GuidIndex != 0)
    {
        Status = STATUS_WMI_GUID_NOT_FOUND;
    }
    else if (BufferAvail < sizeof(BOOLEAN))
    {
        Size = sizeof(BOOLEAN);
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        *(PBOOLEAN)Buffer = DeviceExtension->WaitWakeEnable;
        InstanceLengthArray[0] = sizeof(BOOLEAN);
        Size = sizeof(BOOLEAN);
        Status = STATUS_SUCCESS;
    }

    return WmiCompleteRequest(DeviceObject, Irp, Status, Size, IO_NO_INCREMENT);
}

NTSTATUS
NTAPI
CmBattSetWmiDataBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG BufferSize,
    _In_reads_bytes_(BufferSize) PUCHAR Buffer)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(InstanceIndex);
    PAGED_CODE();

    if (GuidIndex != 0)
        Status = STATUS_WMI_GUID_NOT_FOUND;
    else if (BufferSize < sizeof(BOOLEAN))
        Status = STATUS_INFO_LENGTH_MISMATCH;
    else
        Status = CmBattSetWaitWake(DeviceObject->DeviceExtension, *(PBOOLEAN)Buffer != FALSE);

    return WmiCompleteRequest(DeviceObject, Irp, Status, 0, IO_NO_INCREMENT);
}

NTSTATUS
NTAPI
CmBattSetWmiDataItem(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG DataItemId,
    _In_ ULONG BufferSize,
    _In_reads_bytes_(BufferSize) PUCHAR Buffer)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(InstanceIndex);
    PAGED_CODE();

    /* The wake block has the one item, the enable flag */
    if (GuidIndex != 0 || DataItemId != 1)
        Status = STATUS_WMI_GUID_NOT_FOUND;
    else if (BufferSize < sizeof(BOOLEAN))
        Status = STATUS_INFO_LENGTH_MISMATCH;
    else
        Status = CmBattSetWaitWake(DeviceObject->DeviceExtension, *(PBOOLEAN)Buffer != FALSE);

    return WmiCompleteRequest(DeviceObject, Irp, Status, 0, IO_NO_INCREMENT);
}

NTSTATUS
NTAPI
CmBattWmiDeRegistration(IN PCMBATT_DEVICE_EXTENSION DeviceExtension)
{
    PAGED_CODE();

    /* De-register */
    return IoWMIRegistrationControl(DeviceExtension->FdoDeviceObject,
                                    WMIREG_ACTION_DEREGISTER);
}

NTSTATUS
NTAPI
CmBattWmiRegistration(IN PCMBATT_DEVICE_EXTENSION DeviceExtension)
{
    PAGED_CODE();

    /* GUID information */
    DeviceExtension->WmiLibInfo.GuidCount = sizeof(CmBattWmiGuidList) /
                                            sizeof(WMIGUIDREGINFO);
    DeviceExtension->WmiLibInfo.GuidList = CmBattWmiGuidList;

    /* Callbacks */
    DeviceExtension->WmiLibInfo.QueryWmiRegInfo = CmBattQueryWmiRegInfo;
    DeviceExtension->WmiLibInfo.QueryWmiDataBlock = CmBattQueryWmiDataBlock;
    DeviceExtension->WmiLibInfo.SetWmiDataBlock = CmBattSetWmiDataBlock;
    DeviceExtension->WmiLibInfo.SetWmiDataItem = CmBattSetWmiDataItem;
    DeviceExtension->WmiLibInfo.ExecuteWmiMethod = NULL;
    DeviceExtension->WmiLibInfo.WmiFunctionControl = NULL;

    /* Register */
    return IoWMIRegistrationControl(DeviceExtension->FdoDeviceObject,
                                    WMIREG_ACTION_REGISTER);
}

NTSTATUS
NTAPI
CmBattSystemControl(IN PDEVICE_OBJECT DeviceObject,
                    IN PIRP Irp)
{
    NTSTATUS Status;
    PCMBATT_DEVICE_EXTENSION DeviceExtension;
    PWMILIB_CONTEXT WmiLibContext;
    SYSCTL_IRP_DISPOSITION Disposition = IrpForward;
    PAGED_CODE();
    if (CmBattDebug & 2)
        DbgPrint("CmBatt: SystemControl: %s\n",
                 WMIMinorFunctionString(IoGetCurrentIrpStackLocation(Irp)->MinorFunction));

    /* Acquire the remove lock */
    DeviceExtension = DeviceObject->DeviceExtension;
    Status = IoAcquireRemoveLock(&DeviceExtension->RemoveLock, 0);
    if (!NT_SUCCESS(Status))
    {
        /* It's too late, fail */
        Irp->IoStatus.Status = STATUS_DEVICE_REMOVED;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_REMOVED;
    }

    /* What kind of device is this? */
    WmiLibContext = &DeviceExtension->WmiLibInfo;
    if (DeviceExtension->FdoType == CmBattBattery)
    {
        /* For batteries, let the class driver handle it */
        Status = BatteryClassSystemControl(DeviceExtension->ClassData,
                                           WmiLibContext,
                                           DeviceObject,
                                           Irp,
                                           &Disposition);
    }
    else
    {
        /* Otherwise, call the wmi library directly */
        Status = WmiSystemControl(WmiLibContext,
                                  DeviceObject,
                                  Irp,
                                  &Disposition);
    }

    /* Check what happened */
    switch (Disposition)
    {
        case IrpNotCompleted:

            /* Complete it here */
            if (CmBattDebug & 2) DbgPrint("CmBatt: SystemControl: Irp Not Completed.\n");
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            break;

        case IrpForward:

            /* Forward it to ACPI */
            if (CmBattDebug & 2) DbgPrint("CmBatt: SystemControl: Irp Forward.\n");
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(DeviceExtension->AttachedDevice, Irp);
            break;

        case IrpProcessed:

            /* Nothing to do */
            if (CmBattDebug & 2) DbgPrint("CmBatt: SystemControl: Irp Processed.\n");
            break;

        default:
            ASSERT(FALSE);
    }

    /* Release the lock and return */
    IoReleaseRemoveLock(&DeviceExtension->RemoveLock, 0);
    return Status;
}

/* EOF */
