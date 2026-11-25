/*
 * PROJECT:     ReactOS Simple Peripheral Bus
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Intel LPSS I2C controller driver and SpbCx callbacks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ialpss2i_i2c.h"

/* initguid first so GUID_BUS_INTERFACE_STANDARD gets storage here */
#include <initguid.h>
#include <wdmguid.h>

#define NDEBUG
#include <debug.h>

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD Li2cEvtDeviceAdd;
static EVT_WDF_DRIVER_UNLOAD Li2cEvtDriverUnload;
static EVT_WDF_DEVICE_PREPARE_HARDWARE Li2cEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE Li2cEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY Li2cEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT Li2cEvtD0Exit;
static EVT_SPB_TARGET_CONNECT Li2cEvtTargetConnect;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

/* The I2C part of an ACPI I2cSerialBus descriptor, right after the generic header */
#include <pshpack1.h>
typedef struct _LI2C_SERIAL_BUS_DESCRIPTOR
{
    PNP_SERIAL_BUS_DESCRIPTOR Header;
    ULONG ConnectionSpeed;
    USHORT SlaveAddress;
} LI2C_SERIAL_BUS_DESCRIPTOR, *PLI2C_SERIAL_BUS_DESCRIPTOR;
#include <poppack.h>

/* Type specific flag selecting 10 bit addressing */
#define LI2C_SERIAL_BUS_10BIT 0x0001

/**
 * @brief
 * Reads the address, speed and addressing mode of a new target from its descriptor.
 */
static
NTSTATUS
NTAPI
Li2cEvtTargetConnect(
    _In_ WDFDEVICE Controller,
    _In_ SPBTARGET SpbTarget)
{
    PRH_QUERY_CONNECTION_PROPERTIES_OUTPUT_BUFFER Connection;
    PLI2C_SERIAL_BUS_DESCRIPTOR Descriptor;
    SPB_CONNECTION_PARAMETERS Parameters;
    PLI2C_TARGET Target;

    UNREFERENCED_PARAMETER(Controller);

    PAGED_CODE();

    Target = Li2cGetTarget(SpbTargetGetFileObject(SpbTarget));
    if (Target == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    SPB_CONNECTION_PARAMETERS_INIT(&Parameters);
    SpbTargetGetConnectionParameters(SpbTarget, &Parameters);

    Connection = Parameters.ConnectionParameters;
    if (Connection == NULL || Connection->PropertiesLength < sizeof(PNP_SERIAL_BUS_DESCRIPTOR))
        return STATUS_INVALID_PARAMETER;

    Descriptor = (PLI2C_SERIAL_BUS_DESCRIPTOR)Connection->ConnectionProperties;
    if (Descriptor->Header.SerialBusType != SERIAL_BUS_I2C_DESCRIPTOR_TYPE)
    {
        DPRINT1("iaLPSS2 I2C: connection is bus type %u\n", Descriptor->Header.SerialBusType);
        return STATUS_INVALID_PARAMETER;
    }

    if (Connection->PropertiesLength < sizeof(*Descriptor))
        return STATUS_INVALID_PARAMETER;

    Target->Address = Descriptor->SlaveAddress;
    Target->Speed = Descriptor->ConnectionSpeed;
    Target->TenBit = (Descriptor->Header.TypeSpecificFlags & LI2C_SERIAL_BUS_10BIT) != 0;

    DPRINT("iaLPSS2 I2C: target 0x%02X at %lu Hz\n", Target->Address, Target->Speed);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reads the PCI device id and revision, which pick the default timing.
 */
static
VOID
NTAPI
Li2cQueryPciIdentity(
    _Inout_ PLI2C_DEVICE Device)
{
    BUS_INTERFACE_STANDARD Bus;
    USHORT DeviceId = 0;
    UCHAR Revision = 0xFF;
    NTSTATUS Status;

    PAGED_CODE();

    Status = WdfFdoQueryForInterface(Device->Device,
                                     &GUID_BUS_INTERFACE_STANDARD,
                                     (PINTERFACE)&Bus,
                                     sizeof(Bus),
                                     1,
                                     NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("iaLPSS2 I2C: no PCI bus interface 0x%08lx\n", Status);
        return;
    }

    if (Bus.GetBusData(Bus.Context,
                       PCI_WHICHSPACE_CONFIG,
                       &DeviceId,
                       FIELD_OFFSET(PCI_COMMON_HEADER, DeviceID),
                       sizeof(DeviceId)) == sizeof(DeviceId))
    {
        Device->PciDeviceId = DeviceId;
    }

    if (Bus.GetBusData(Bus.Context,
                       PCI_WHICHSPACE_CONFIG,
                       &Revision,
                       FIELD_OFFSET(PCI_COMMON_HEADER, RevisionID),
                       sizeof(Revision)) == sizeof(Revision))
    {
        Device->Revision = Revision;
    }

    if (Bus.InterfaceDereference != NULL)
        Bus.InterfaceDereference(Bus.Context);
}

/**
 * @brief
 * Tells whether the controller is the ACPI enumerated Cherry Trail one, from its hardware ids.
 */
static
BOOLEAN
NTAPI
Li2cIsCherryTrail(
    _In_ WDFDEVICE Device)
{
    static const PCWSTR CherryTrailIds[] =
    {
        L"ACPI\\808622C1",
        L"ACPI\\VEN_8086&DEV_22C1",
    };
    PDEVICE_OBJECT Pdo;
    PWSTR Ids;
    PWSTR Id;
    ULONG Length = 0;
    ULONG Index;
    BOOLEAN Found = FALSE;
    NTSTATUS Status;

    PAGED_CODE();

    Pdo = WdfDeviceWdmGetPhysicalDevice(Device);
    Status = IoGetDeviceProperty(Pdo, DevicePropertyHardwareID, 0, NULL, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL || Length == 0)
        return FALSE;

    Ids = ExAllocatePoolZero(PagedPool, Length + 2 * sizeof(WCHAR), LI2C_POOL_TAG);
    if (Ids == NULL)
        return FALSE;

    Status = IoGetDeviceProperty(Pdo, DevicePropertyHardwareID, Length, Ids, &Length);
    if (NT_SUCCESS(Status))
    {
        for (Id = Ids; *Id != UNICODE_NULL && !Found; Id += wcslen(Id) + 1)
        {
            for (Index = 0; Index < RTL_NUMBER_OF(CherryTrailIds); Index++)
            {
                if (_wcsicmp(Id, CherryTrailIds[Index]) == 0)
                    Found = TRUE;
            }
        }
    }

    ExFreePoolWithTag(Ids, LI2C_POOL_TAG);
    return Found;
}

/**
 * @brief
 * Maps the controller BAR; one or two memory resources and one interrupt are expected.
 */
static
NTSTATUS
NTAPI
Li2cEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PLI2C_DEVICE Context = Li2cGetDevice(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    ULONG PrivateOffset;
    ULONG Interrupts = 0;
    ULONG Memories = 0;
    ULONG Shared;
    ULONG Count;
    ULONG Index;

    UNREFERENCED_PARAMETER(ResourcesRaw);

    PAGED_CODE();

    /* A bus shared with the PUNIT needs its hardware semaphore, which is not implemented */
    if (Context->CherryTrail && Li2cEvaluateInteger(Context, (ULONG)'MES_', &Shared) && Shared == 1)
    {
        DPRINT1("iaLPSS2 I2C: controller is shared with the PUNIT, not starting it\n");
        return STATUS_NOT_SUPPORTED;
    }

    PrivateOffset = Context->CherryTrail ? LPSS_PRIVATE_CHT : LPSS_PRIVATE;

    Count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (Index = 0; Index < Count; Index++)
    {
        Descriptor = WdfCmResourceListGetDescriptor(ResourcesTranslated, Index);
        if (Descriptor == NULL)
            continue;

        if (Descriptor->Type == CmResourceTypeInterrupt)
        {
            Interrupts++;
            continue;
        }

        if (Descriptor->Type != CmResourceTypeMemory)
            continue;

        /* The second BAR mirrors PCI config space, Cherry Trail powers the controller through it */
        if (Memories++ != 0)
        {
            if (Context->CherryTrail && Memories == 2)
            {
                Context->ConfigLength = Descriptor->u.Memory.Length;
                Context->Config = MmMapIoSpace(Descriptor->u.Memory.Start, Context->ConfigLength, MmNonCached);
                if (Context->Config == NULL)
                    return STATUS_INSUFFICIENT_RESOURCES;
            }

            continue;
        }

        Context->CoreLength = Descriptor->u.Memory.Length;
        Context->CorePhysical = Descriptor->u.Memory.Start;
        Context->Core = MmMapIoSpace(Descriptor->u.Memory.Start, Context->CoreLength, MmNonCached);
        if (Context->Core == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Context->Private = Context->Core + PrivateOffset;
    }

    if (Memories < 1 || Memories > 2 || Interrupts != 1 || Context->CoreLength < PrivateOffset + 0x100)
    {
        DPRINT1("iaLPSS2 I2C: %lu memory and %lu interrupt resources\n", Memories, Interrupts);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!Context->CherryTrail)
        Li2cQueryPciIdentity(Context);

    Li2cLoadPlatformDefaults(Context);
    Li2cLoadAcpiTiming(Context);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
Li2cEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PLI2C_DEVICE Context = Li2cGetDevice(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    PAGED_CODE();

    Li2cHardwareRelease(Context);

    if (Context->Config != NULL)
    {
        MmUnmapIoSpace(Context->Config, Context->ConfigLength);
        Context->Config = NULL;
    }

    if (Context->Core != NULL)
    {
        MmUnmapIoSpace(Context->Core, Context->CoreLength);
        Context->Core = NULL;
        Context->Private = NULL;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
Li2cEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);

    Li2cHardwareInitialize(Li2cGetDevice(Device));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
Li2cEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);

    Li2cHardwareQuiesce(Li2cGetDevice(Device));
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Creates the controller. SpbDeviceInitConfig has to run before any other device init call.
 */
static
NTSTATUS
NTAPI
Li2cEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpCallbacks;
    SPB_CONTROLLER_CONFIG ControllerConfig;
    WDF_INTERRUPT_CONFIG InterruptConfig;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_TIMER_CONFIG TimerConfig;
    PLI2C_DEVICE Context;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);

    PAGED_CODE();

    Status = SpbDeviceInitConfig(DeviceInit);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("iaLPSS2 I2C: SpbDeviceInitConfig failed 0x%08lx\n", Status);
        return Status;
    }

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpCallbacks);
    PnpCallbacks.EvtDevicePrepareHardware = Li2cEvtPrepareHardware;
    PnpCallbacks.EvtDeviceReleaseHardware = Li2cEvtReleaseHardware;
    PnpCallbacks.EvtDeviceD0Entry = Li2cEvtD0Entry;
    PnpCallbacks.EvtDeviceD0Exit = Li2cEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, LI2C_DEVICE);
    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("iaLPSS2 I2C: WdfDeviceCreate failed 0x%08lx\n", Status);
        return Status;
    }

    Context = Li2cGetDevice(Device);
    Context->Device = Device;
    Context->CherryTrail = Li2cIsCherryTrail(Device);

    SPB_CONTROLLER_CONFIG_INIT(&ControllerConfig);
    ControllerConfig.PowerManaged = WdfTrue;
    ControllerConfig.EvtSpbTargetConnect = Li2cEvtTargetConnect;
    ControllerConfig.EvtSpbIoRead = Li2cEvtIoRead;
    ControllerConfig.EvtSpbIoWrite = Li2cEvtIoWrite;
    ControllerConfig.EvtSpbIoSequence = Li2cEvtIoSequence;

    Status = SpbDeviceInitialize(Device, &ControllerConfig);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("iaLPSS2 I2C: SpbDeviceInitialize failed 0x%08lx\n", Status);
        return Status;
    }

    /* SpbCx hangs this on every target before EvtSpbTargetConnect runs */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, LI2C_TARGET);
    SpbControllerSetTargetAttributes(Device, &Attributes);

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    Status = WdfSpinLockCreate(&Attributes, &Context->Lock);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_TIMER_CONFIG_INIT(&TimerConfig, Li2cEvtDelayTimer);
    TimerConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    Status = WdfTimerCreate(&TimerConfig, &Attributes, &Context->DelayTimer);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_INTERRUPT_CONFIG_INIT(&InterruptConfig, Li2cEvtInterruptIsr, Li2cEvtInterruptDpc);
    Status = WdfInterruptCreate(Device, &InterruptConfig, WDF_NO_OBJECT_ATTRIBUTES, &Context->Interrupt);
    if (!NT_SUCCESS(Status))
        DPRINT1("iaLPSS2 I2C: WdfInterruptCreate failed 0x%08lx\n", Status);

    return Status;
}

static
VOID
NTAPI
Li2cEvtDriverUnload(
    _In_ WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);

    SpbCxStubUnbindClass();
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    NTSTATUS Status;

    WDF_DRIVER_CONFIG_INIT(&Config, Li2cEvtDeviceAdd);
    Config.EvtDriverUnload = Li2cEvtDriverUnload;
    Config.DriverPoolTag = LI2C_POOL_TAG;

    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status))
        return Status;

    return SpbCxStubBindClass();
}
