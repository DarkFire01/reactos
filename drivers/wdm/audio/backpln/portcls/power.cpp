/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel Streaming
 * FILE:            drivers/wdm/audio/backpln/portcls/power.cpp
 * PURPOSE:         Power support functions
 * PROGRAMMER:      Johannes Anderwald
 */

#include "private.hpp"

#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
PcRegisterAdapterPowerManagement(
    IN  PUNKNOWN pUnknown,
    IN  PVOID pvContext)
{
    NTSTATUS Status;
    PDEVICE_OBJECT pDeviceObject;
    PPCLASS_DEVICE_EXTENSION DeviceExt;
    IAdapterPowerManagement * pPower;

    DPRINT("PcRegisterAdapterPowerManagement pUnknown %p pvContext %p\n", pUnknown, pvContext);
    PC_ASSERT_IRQL_EQUAL(PASSIVE_LEVEL);

    if (!pUnknown || !pvContext)
        return STATUS_INVALID_PARAMETER;

    pDeviceObject = (PDEVICE_OBJECT)pvContext;
    DeviceExt = (PPCLASS_DEVICE_EXTENSION)pDeviceObject->DeviceExtension;

    Status = pUnknown->QueryInterface(IID_IAdapterPowerManagement, (PVOID*)&pPower);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("PcRegisterAdapterPowerManagement no IAdapterPowerManagement interface %x\n", Status);
        DeviceExt->AdapterPowerManagement = NULL;
        return STATUS_SUCCESS;
    }

    ASSERT(DeviceExt->AdapterPowerManagement == NULL);
    DeviceExt->AdapterPowerManagement = pPower;
    DPRINT("PcRegisterAdapterPowerManagement success %x\n", Status);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PcUnregisterAdapterPowerManagement(
    IN PDEVICE_OBJECT DeviceObject)
{
    PPCLASS_DEVICE_EXTENSION DeviceExt;

    DPRINT("PcUnregisterAdapterPowerManagement pUnknown %p pvContext %p\n", DeviceObject);
    PC_ASSERT_IRQL_EQUAL(PASSIVE_LEVEL);

    if (!DeviceObject)
        return STATUS_INVALID_PARAMETER;

    DeviceExt = (PPCLASS_DEVICE_EXTENSION)DeviceObject->DeviceExtension;

    if (DeviceExt->AdapterPowerManagement)
    {
        DeviceExt->AdapterPowerManagement->Release();
    }
    DeviceExt->AdapterPowerManagement = NULL;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
PwrCompletionCallback(
    IN PDEVICE_OBJECT DeviceObject,
    IN UCHAR MinorFunction,
    IN POWER_STATE PowerState,
    IN PVOID Context,
    IN PIO_STATUS_BLOCK IoStatus)
{
    KeSetEvent((PRKEVENT)Context, IO_NO_INCREMENT, FALSE);
}

NTSTATUS
NTAPI
PcRequestNewPowerState(
    IN  PDEVICE_OBJECT DeviceObject,
    IN  DEVICE_POWER_STATE RequestedNewState)
{
    KEVENT Event;
    NTSTATUS Status;
    POWER_STATE PowerState;
    PPCLASS_DEVICE_EXTENSION DeviceExt;

    PC_ASSERT_IRQL_EQUAL(PASSIVE_LEVEL);

    if (!DeviceObject || !RequestedNewState)
        return STATUS_INVALID_PARAMETER;

    DeviceExt = (PPCLASS_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    KeInitializeEvent(&Event, SynchronizationEvent, FALSE);

    PowerState.DeviceState = RequestedNewState;
    PowerState.SystemState = PowerSystemUnspecified;

    Status = PoRequestPowerIrp(DeviceExt->PhysicalDeviceObject, IRP_MN_SET_POWER, PowerState, PwrCompletionCallback, (PVOID)&Event, NULL);
    if (NT_SUCCESS(Status))
    {
        KeWaitForSingleObject((PVOID)&Event, Executive, KernelMode, FALSE, NULL);
    }

    return Status;
}

/** @brief The IPortClsPower every port hands out, it works on the adapter's device object */
class CPortClsPower : public CUnknownImpl<IPortClsPower>
{
public:
    STDMETHODIMP QueryInterface(REFIID InterfaceId, PVOID *Interface);

    IMP_IPortClsPower;

    CPortClsPower(IUnknown *OuterUnknown)
    {
    }
    virtual ~CPortClsPower()
    {
    }
};

NTSTATUS
NTAPI
CPortClsPower::QueryInterface(
    _In_ REFIID refiid,
    _Out_ PVOID *Output)
{
    if (IsEqualGUIDAligned(refiid, IID_IPortClsPower) ||
        IsEqualGUIDAligned(refiid, IID_IUnknown))
    {
        *Output = PVOID(PPORTCLSPOWER(this));
        PUNKNOWN(*Output)->AddRef();
        return STATUS_SUCCESS;
    }

    *Output = NULL;
    return STATUS_INVALID_PARAMETER;
}

NTSTATUS
NTAPI
CPortClsPower::RegisterAdapterPowerManagement(
    _In_ PUNKNOWN pUnknown,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    return PcRegisterAdapterPowerManagement(pUnknown, DeviceObject);
}

NTSTATUS
NTAPI
CPortClsPower::UnregisterAdapterPowerManagement(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    return PcUnregisterAdapterPowerManagement(DeviceObject);
}

NTSTATUS
NTAPI
CPortClsPower::SetIdlePowerManagement(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ BOOLEAN bEnabled)
{
    PPCLASS_DEVICE_EXTENSION DeviceExt;

    if (DeviceObject == NULL)
        return STATUS_INVALID_PARAMETER;

    DeviceExt = (PPCLASS_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    if (DeviceExt == NULL)
        return STATUS_INVALID_PARAMETER;

    /* Without a runtime power framework there is nothing to idle, the choice is only kept */
    DeviceExt->IdlePowerManagement = bEnabled;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NewPortClsPower(
    _Out_ PPORTCLSPOWER *OutPower)
{
    CPortClsPower *This;

    This = new(NonPagedPool, TAG_PORTCLASS) CPortClsPower(NULL);
    if (This == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    This->AddRef();
    *OutPower = (PPORTCLSPOWER)This;
    return STATUS_SUCCESS;
}
