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

/* Custom target device event that tells user mode a device lost its host */
static const GUID RdHostProblemEvent =
{ 0xc43d25bd, 0x9346, 0x40ee, { 0xa2, 0xd2, 0xd7, 0x0c, 0x15, 0xf8, 0xb7, 0x5b } };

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
    m_HidMarshalling(RD_HID_MARSHALLING_DEFAULT),
    m_MethodNeitherIoctls(FALSE),
    m_CloseProcess(NULL),
    m_Process(NULL),
    m_OpenProcessStatus(STATUS_UNSUCCESSFUL),
    m_IsCompanion(FALSE),
    m_KernelServiceName(NULL),
    m_HasProblem(FALSE),
    m_Disabled(0),
    m_MarkedForDelete(FALSE),
    m_DiagnosticsKey(NULL),
    m_ModuleCount(0),
    m_IsLegacyStack(FALSE),
    m_CreateDeviceStackStatus(STATUS_UNSUCCESSFUL),
    m_DevnodeContext(NULL),
    m_CloseDeviceStack(NULL),
    m_Ctrl(NULL),
    m_DeferBufferRetrieval(FALSE),
    m_DirectIoForReadWrite(FALSE),
    m_DirectIoForIoctl(FALSE),
    m_PowerPolicyOwner(FALSE),
    m_DirectThreshold(RD_MIN_DIRECT_THRESHOLD),
    m_HasWudfxPdb(FALSE),
    m_HasWppPdb(FALSE),
    m_StartDeviceStatus(STATUS_DEVICE_NOT_READY),
    m_RawResources(NULL),
    m_TranslatedResources(NULL),
    m_RemoveTracker(NULL),
    m_SurpriseTracker(NULL),
    m_CancelTracker(NULL),
    m_SystemPowerTracker(NULL),
    m_DevicePowerTracker(NULL)
{
    NTSTATUS Status = m_Status;
    ULONG Flags;

    InitializeListHead(&m_Link);
    InitializeListHead(&m_Modules);
    KeInitializeEvent(&m_CloseProcessDone, NotificationEvent, FALSE);
    RtlZeroMemory(&m_HostProblem, sizeof(m_HostProblem));
    RtlZeroMemory(&m_WudfxPdb, sizeof(m_WudfxPdb));
    RtlZeroMemory(&m_WppPdb, sizeof(m_WppPdb));
    m_IsCompanion = Driver->IsCompanion();
    m_AllowImpersonation = FALSE;
    m_ImpersonationLevel = SecurityAnonymous;
    m_OpenFiles = 0;

    if (!NT_SUCCESS(Status))
        return;

    Status = LoadDeviceSettings();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Device settings for %S unreadable (0x%lx)\n", m_Name, Status);
        goto Exit;
    }

    OpenDiagnosticsKey();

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
    ReleaseTrackers();

    if (m_CloseProcess != NULL)
        delete m_CloseProcess;

    if (m_CloseDeviceStack != NULL)
        delete m_CloseDeviceStack;

    if (m_Ctrl != NULL)
    {
        m_Ctrl->MarkForDelete();
        delete m_Ctrl;
        m_Ctrl = NULL;
    }

    ClearResources();
    FreeDriverInfo();
    CloseDiagnosticsKey();

    if (m_Process != NULL)
    {
        m_Driver->ReleaseProcess(m_Process);
        m_Process = NULL;
    }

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
    HANDLE DeviceKey = NULL;
    HANDLE WudfKey = NULL;
    BOOLEAN HavePolicy = FALSE;
    ULONG Value;
    NTSTATUS Status;

    Status = IoOpenDeviceRegistryKey(m_Pdo, PLUGPLAY_REGKEY_DEVICE, RD_DEVICE_KEY_ACCESS, &DeviceKey);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RdOpenKey(DeviceKey, L"WUDF", RD_DEVICE_KEY_ACCESS, &WudfKey);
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

    if (RdReadDword(WudfKey, L"HidMarshalling", &Value) && Value < RD_HID_MARSHALLING_DEFAULT)
        m_HidMarshalling = Value;

    /* Without a level the host may not impersonate the clients of this device */
    if (RdReadDword(WudfKey, L"ImpersonationLevel", &Value) && Value <= SecurityDelegation)
    {
        m_AllowImpersonation = TRUE;
        m_ImpersonationLevel = (SECURITY_IMPERSONATION_LEVEL)Value;
    }

    ZwClose(WudfKey);
    return STATUS_SUCCESS;
}

/* Volatile key where tools find the host and transfer modes of a device */
VOID
ReflectorFdo::OpenDiagnosticsKey(VOID)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;
    HANDLE DeviceKey;
    NTSTATUS Status;

    Status = IoOpenDeviceRegistryKey(m_Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_CREATE_SUB_KEY, &DeviceKey);
    if (!NT_SUCCESS(Status))
        return;

    RtlInitUnicodeString(&Name, RD_DIAGNOSTICS_KEY);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, DeviceKey, NULL);

    Status = ZwCreateKey(&m_DiagnosticsKey,
                         KEY_QUERY_VALUE | KEY_SET_VALUE,
                         &ObjectAttributes,
                         0,
                         NULL,
                         REG_OPTION_VOLATILE,
                         NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Diagnostics key for %S not created (0x%lx)\n", m_Name, Status);
        m_DiagnosticsKey = NULL;
    }

    ZwClose(DeviceKey);
}

VOID
ReflectorFdo::CloseDiagnosticsKey(VOID)
{
    static const PCWSTR Values[] = { L"HostPid", L"RwTransferMode", L"IoctlTransferMode", L"RetrievalMode" };
    UNICODE_STRING Name;
    ULONG Index;

    if (m_DiagnosticsKey == NULL)
        return;

    for (Index = 0; Index < RTL_NUMBER_OF(Values); Index++)
    {
        RtlInitUnicodeString(&Name, Values[Index]);
        ZwDeleteValueKey(m_DiagnosticsKey, &Name);
    }

    ZwClose(m_DiagnosticsKey);
    m_DiagnosticsKey = NULL;
}

VOID
ReflectorFdo::WriteDiagnosticsDword(
    _In_ PCWSTR ValueName,
    _In_ ULONG Value)
{
    UNICODE_STRING Name;

    if (m_DiagnosticsKey == NULL)
        return;

    RtlInitUnicodeString(&Name, ValueName);
    ZwSetValueKey(m_DiagnosticsKey, &Name, 0, REG_DWORD, &Value, sizeof(Value));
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

/**
 * @brief Host timeout in seconds; a power request also has to beat the power watchdog.
 * @return 0 when the watchdog leaves no time for the host.
 */
ULONG
ReflectorFdo::HostTimeoutSeconds(
    _In_ BOOLEAN PowerRequest)
{
    ULONG Seconds = (m_Process != NULL) ? m_Process->HostTimeoutSeconds() : RD_DEFAULT_HOST_TIMEOUT_SECONDS;
    ULONG Remaining = 0;

    if (!PowerRequest || Seconds == 0)
        return Seconds;

    if (!PoQueryWatchdogTime(m_Pdo, &Remaining))
        return Seconds;

    if (Remaining <= RD_WATCHDOG_MARGIN_SECONDS)
        return 0;

    Remaining -= RD_WATCHDOG_MARGIN_SECONDS;
    return (Remaining < Seconds) ? Remaining : Seconds;
}

/**
 * @brief Gives up on the host for this device. Only the first problem counts.
 */
VOID
ReflectorFdo::DisableDevice(
    _In_ const WUDF_PROBLEM *Problem)
{
    union
    {
        TARGET_DEVICE_CUSTOM_NOTIFICATION Notification;
        UCHAR Bytes[FIELD_OFFSET(TARGET_DEVICE_CUSTOM_NOTIFICATION, CustomDataBuffer) + sizeof(ULONG)];
    } Report;
    NTSTATUS Status;

    if (InterlockedCompareExchange(&m_Disabled, 1, 0) != 0)
        return;

    m_HostProblem = *Problem;
    if (!NT_SUCCESS(m_StartDeviceStatus))
        m_HostProblem.DeviceStarted = WudfDeviceStartState_NotStarted;
    else
        m_HostProblem.DeviceStarted = m_MarkedForDelete ? WudfDeviceStartState_Removed : WudfDeviceStartState_Started;
    m_HasProblem = TRUE;

    DPRINT1("WUDFRd: %S disabled: problem %d, message 0x%x, irp 0x%x, status 0x%lx\n",
            m_Name,
            Problem->ProblemCode,
            Problem->Message,
            Problem->IrpInfo,
            Problem->Status);

    RtlZeroMemory(&Report, sizeof(Report));
    Report.Notification.Version = 1;
    Report.Notification.Size = sizeof(Report.Bytes);
    Report.Notification.Event = RdHostProblemEvent;
    Report.Notification.FileObject = NULL;
    Report.Notification.NameBufferOffset = -1;

    Status = IoReportTargetDeviceChangeAsynchronous(m_Pdo, &Report.Notification, NULL, NULL);
    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: Host problem event for %S not reported (0x%lx)\n", m_Name, Status);

    /* PnP asks for the device state next and finds it failed */
    IoInvalidateDeviceState(m_Pdo);

    if (NT_SUCCESS(m_OpenProcessStatus))
        SendCloseProcess();
}

NTSTATUS
ReflectorFdo::OnPnp(
    _In_ PIRP Irp)
{
    return DispatchPnpPower(Irp);
}

NTSTATUS
ReflectorFdo::OnPower(
    _In_ PIRP Irp)
{
    return DispatchPnpPower(Irp);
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
    BOOLEAN OpenSent = FALSE;
    BOOLEAN CreateSent = FALSE;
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

    /* The host exists once OpenProcess returns; each step below talks to it */
    Status = Fdo->OpenHostProcess();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: No host for %S (0x%lx)\n", PdoName, Status);
        goto Fail;
    }

    OpenSent = TRUE;

    Status = Fdo->PopulateDriverInfo();
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = Fdo->PrepareToCommunicateWithHost();
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = Fdo->SendCreateDeviceStack();
    if (!NT_SUCCESS(Status))
        goto Fail;

    CreateSent = TRUE;

    Status = Fdo->PrepareToSendAddDevice();
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = Fdo->SendAddDevice();
    if (!NT_SUCCESS(Status))
        goto Fail;

    DPRINT1("WUDFRd: %S added to its host\n", PdoName);
    goto Exit;

Fail:
    DPRINT1("WUDFRd: AddDevice for %S failed (0x%lx)\n", PdoName, Status);
    Fdo->PrepareForDelete();
    Fdo->SendTeardownOnAddDeviceFailure(CreateSent, OpenSent);
    Fdo->MarkForDelete();
    delete Fdo;

Exit:
    ExFreePoolWithTag(PdoName, RD_POOL_TAG);
    return Status;
}
