/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device stack setup in the host: driver list, CREATE_DEVICE_STACK and ADD_DEVICE
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* Longest service name the WUDF services key accepts */
#define RD_MAX_SERVICE_CCH 256

/* Page granularity of the direct transfer threshold */
#define RD_THRESHOLD_GRANULARITY 0x1000

WudfProblem
NTAPI
RdMapSendProblem(
    _In_ NTSTATUS Status)
{
    if (Status == STATUS_DRIVER_PROCESS_TERMINATED)
        return WudfProblem_Disconnect;

    if (Status == STATUS_IO_TIMEOUT)
        return WudfProblem_Timeout;

    return WudfProblem_SendFailure;
}

VOID
NTAPI
RdFillProblem(
    _Out_ PWUDF_PROBLEM Problem,
    _In_ WudfProblem Code,
    _In_ UCHAR Message,
    _In_ NTSTATUS Status)
{
    RtlZeroMemory(Problem, sizeof(*Problem));
    Problem->ProblemCode = Code;
    Problem->Detector = WdfComponentReflector;
    Problem->ExitCode = WdfHostExit_CodeUnknown;
    Problem->Operation = WudfOperation_Pnp;
    Problem->Message = Message;
    Problem->Status = Status;
    Problem->DeviceStarted = WudfDeviceStartState_Unknown;
}

/* Relative wait for a host reply; a host under a debugger waits forever in practice */
LONGLONG
NTAPI
RdSecondsToTimeout(
    _In_ ULONG Seconds)
{
    if (Seconds == 0)
        return RD_ONE_SECOND;

    return RD_ONE_SECOND * (LONGLONG)Seconds;
}

/* Driver list */

static
VOID
RdFreeModule(
    _In_ PRD_MODULE Module)
{
    if (Module->ImageName != NULL)
        ExFreePoolWithTag(Module->ImageName, RD_POOL_TAG);

    if (Module->ServiceName != NULL)
        ExFreePoolWithTag(Module->ServiceName, RD_POOL_TAG);

    ExFreePoolWithTag(Module, RD_POOL_TAG);
}

VOID
ReflectorFdo::FreeDriverInfo(VOID)
{
    PLIST_ENTRY Entry;

    while (!IsListEmpty(&m_Modules))
    {
        Entry = RemoveHeadList(&m_Modules);
        RdFreeModule(CONTAINING_RECORD(Entry, RD_MODULE, Link));
    }

    m_ModuleCount = 0;
}

/**
 * @brief Steps through a REG_MULTI_SZ value; RdQueryValue left a terminator past the data.
 * @return The next string, or NULL at the first empty one.
 */
static
PCWSTR
RdNextString(
    _In_ PKEY_VALUE_PARTIAL_INFORMATION Value,
    _Inout_ PULONG Offset)
{
    PCWSTR Start = (PCWSTR)(Value->Data + *Offset);
    PCWSTR Cursor = Start;

    if (*Offset >= Value->DataLength || *Start == UNICODE_NULL)
        return NULL;

    while (*Cursor != UNICODE_NULL)
        Cursor++;

    *Offset += (ULONG)((Cursor - Start) + 1) * sizeof(WCHAR);
    return Start;
}

/**
 * @brief Adds a driver and, ahead of it, the class extensions it names.
 */
NTSTATUS
ReflectorFdo::AddModules(
    _In_ PCWSTR ServiceName,
    _In_ ULONG Depth)
{
    PKEY_VALUE_PARTIAL_INFORMATION Value = NULL;
    UNICODE_STRING Path = { 0 };
    PRD_MODULE Module = NULL;
    HANDLE Key = NULL;
    PCWSTR FileName;
    PCWSTR Extension;
    ULONG Offset;
    SIZE_T NameCch;
    ULONG PathCch;
    BOOLEAN Legacy;
    NTSTATUS Status;

    Status = RtlStringCchLengthW(ServiceName, RD_MAX_SERVICE_CCH + 1, &NameCch);
    if (!NT_SUCCESS(Status) || NameCch == 0 || NameCch > RD_MAX_SERVICE_CCH)
        return STATUS_INVALID_PARAMETER;

    Path.MaximumLength = (USHORT)(sizeof(RD_WUDF_SERVICES_KEY L"\\") + NameCch * sizeof(WCHAR));
    Path.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED, Path.MaximumLength, RD_POOL_TAG);
    if (Path.Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlAppendUnicodeToString(&Path, RD_WUDF_SERVICES_KEY L"\\");
    RtlAppendUnicodeToString(&Path, ServiceName);

    Status = RdOpenKey(NULL, Path.Buffer, KEY_READ, &Key);
    ExFreePoolWithTag(Path.Buffer, RD_POOL_TAG);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: No WUDF service key for %S (0x%lx)\n", ServiceName, Status);
        return Status;
    }

    Module = (PRD_MODULE)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Module), RD_POOL_TAG);
    if (Module == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Status = RdQueryValue(Key, L"ImagePath", &Value);
    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Value->Type != REG_SZ && Value->Type != REG_EXPAND_SZ)
    {
        Status = STATUS_OBJECT_TYPE_MISMATCH;
        goto Exit;
    }

    /* Only the file name goes to the host, which reports modules by file name */
    PathCch = Value->DataLength / sizeof(WCHAR);
    FileName = WudfImageFileName((PCWSTR)Value->Data, PathCch, &Module->ImageNameCb);

    Module->ImageName = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                               Module->ImageNameCb + sizeof(WCHAR),
                                               RD_POOL_TAG);
    if (Module->ImageName == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    RtlCopyMemory(Module->ImageName, FileName, Module->ImageNameCb);

    if (!RdReadDword(Key, L"WdfMajorVersion", &Module->MajorVersion))
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Exit;
    }

    /* UMDF 1 and UMDF 2 drivers never share a stack */
    Legacy = (Module->MajorVersion < 2);
    if (m_ModuleCount != 0 && Legacy != m_IsLegacyStack)
    {
        DPRINT1("WUDFRd: %S mixes framework versions in one stack\n", ServiceName);
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    m_IsLegacyStack = Legacy;

    if (!RdReadDword(Key, L"WdfMinorVersion", &Module->MinorVersion))
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Exit;
    }

    Module->ServiceName = RdDuplicateString(ServiceName);
    if (Module->ServiceName == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    ExFreePoolWithTag(Value, RD_POOL_TAG);
    Value = NULL;

    /* A class extension that cannot be read only costs its own record */
    if (Depth < RD_MAX_EXTENSION_DEPTH &&
        NT_SUCCESS(RdQueryValue(Key, L"WdfExtensions", &Value)) &&
        Value->Type == REG_MULTI_SZ)
    {
        Offset = 0;
        while ((Extension = RdNextString(Value, &Offset)) != NULL)
        {
            Status = AddModules(Extension, Depth + 1);
            if (!NT_SUCCESS(Status))
                DPRINT1("WUDFRd: Class extension %S skipped (0x%lx)\n", Extension, Status);
        }
    }

    InsertTailList(&m_Modules, &Module->Link);
    m_ModuleCount += 1;
    Module = NULL;
    Status = STATUS_SUCCESS;

Exit:
    if (Value != NULL)
        ExFreePoolWithTag(Value, RD_POOL_TAG);

    if (Module != NULL)
        RdFreeModule(Module);

    ZwClose(Key);
    return Status;
}

/**
 * @brief Reads the stack's drivers from the DriverList value of the device's WUDF key.
 */
NTSTATUS
ReflectorFdo::PopulateDriverInfo(VOID)
{
    PKEY_VALUE_PARTIAL_INFORMATION Value = NULL;
    HANDLE DeviceKey = NULL;
    HANDLE WudfKey = NULL;
    PCWSTR Name;
    ULONG Offset;
    NTSTATUS Status;

    FreeDriverInfo();

    Status = IoOpenDeviceRegistryKey(m_Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &DeviceKey);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RdOpenKey(DeviceKey, L"WUDF", KEY_READ, &WudfKey);
    ZwClose(DeviceKey);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RdQueryValue(WudfKey, L"DriverList", &Value);
    ZwClose(WudfKey);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: No DriverList for %S (0x%lx)\n", m_Name, Status);
        return Status;
    }

    if (Value->Type != REG_MULTI_SZ)
    {
        ExFreePoolWithTag(Value, RD_POOL_TAG);
        return STATUS_INVALID_PARAMETER;
    }

    Offset = 0;
    while (NT_SUCCESS(Status) && (Name = RdNextString(Value, &Offset)) != NULL)
        Status = AddModules(Name, 0);

    ExFreePoolWithTag(Value, RD_POOL_TAG);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Driver list of %S unusable (0x%lx)\n", m_Name, Status);
        FreeDriverInfo();
    }

    return Status;
}

/* Host connection */

NTSTATUS
ReflectorFdo::PreallocateTracker(
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction,
    _Inout_ RdPnpTracker **Slot)
{
    RdPnpTracker *Tracker;
    BOOLEAN AssumeDisabled;
    NTSTATUS Status;

    /* A tracker left from an earlier query is still good */
    if (*Slot != NULL)
        return STATUS_SUCCESS;

    AssumeDisabled = (m_Process == NULL || m_Process->Port(RdHostPortSystemEvent) == NULL);

    Status = RdPnpTracker::Create(this, NULL, MajorFunction, MinorFunction, AssumeDisabled, &Tracker);
    if (!NT_SUCCESS(Status))
        return Status;

    if (InterlockedCompareExchangePointer((PVOID *)Slot, Tracker, NULL) != NULL)
        Tracker->Release();

    return STATUS_SUCCESS;
}

/**
 * @brief Connects to the host and sets aside the trackers that teardown must never fail to get.
 */
NTSTATUS
ReflectorFdo::PrepareToCommunicateWithHost(VOID)
{
    NTSTATUS Status;

    if (m_Process == NULL)
        return STATUS_UNSUCCESSFUL;

    Status = m_Process->ConnectToProcess();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PreallocateTracker(IRP_MJ_PNP, IRP_MN_REMOVE_DEVICE, &m_RemoveTracker);
    if (NT_SUCCESS(Status))
        Status = PreallocateTracker(IRP_MJ_PNP, IRP_MN_SURPRISE_REMOVAL, &m_SurpriseTracker);

    if (NT_SUCCESS(Status))
        Status = PreallocateTracker(IRP_MJ_POWER, IRP_MN_SET_POWER, &m_SystemPowerTracker);

    if (NT_SUCCESS(Status))
        Status = PreallocateTracker(IRP_MJ_POWER, IRP_MN_SET_POWER, &m_DevicePowerTracker);

    return Status;
}

/* HID minidrivers get the HID marshaller unless the INF says otherwise */
static
BOOLEAN
RdWantsHidMarshaller(
    _In_ PDEVICE_OBJECT Pdo,
    _In_ ULONG Setting)
{
    WCHAR Enumerator[16];
    ULONG Cb = 0;

    if (Setting != RD_HID_MARSHALLING_DEFAULT)
        return (Setting == RD_HID_MARSHALLING_ENABLED);

    if (!NT_SUCCESS(IoGetDeviceProperty(Pdo,
                                        DevicePropertyEnumeratorName,
                                        sizeof(Enumerator),
                                        Enumerator,
                                        &Cb)))
    {
        return FALSE;
    }

    return (_wcsicmp(Enumerator, L"HID") == 0);
}

/**
 * @brief Asks the host for a device stack; CLOSE_DEVICE_STACK is built now so removal never lacks memory.
 */
NTSTATUS
ReflectorFdo::SendCreateDeviceStack(VOID)
{
    PWUDFMESSAGE_CREATE_DEVICE_STACK Body;
    PWUDFMESSAGE_CREATE_DEVICE_STACK_REPLY Reply;
    PWUDFMESSAGE_CLOSE_DEVICE_STACK CloseBody;
    KmLpcRequest *Close = NULL;
    KmLpcRequest *Create = NULL;
    KmLpcClient *Port = m_Process->Port(RdHostPortSystemEvent);
    WUDF_PROBLEM Problem;
    NTSTATUS Status;

    if (Port == NULL)
        return STATUS_UNSUCCESSFUL;

    Status = KmLpcRequest::Create(Port,
                                  sizeof(*CloseBody),
                                  sizeof(WUDFMESSAGE_CLOSE_DEVICE_STACK_REPLY),
                                  0,
                                  0,
                                  TRUE,
                                  &Close);
    if (!NT_SUCCESS(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KmLpcRequest::Create(Port, sizeof(*Body), sizeof(*Reply), 0, 0, TRUE, &Create);
    if (!NT_SUCCESS(Status))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Body = (PWUDFMESSAGE_CREATE_DEVICE_STACK)Create->Body(sizeof(*Body));
    RtlZeroMemory(Body, sizeof(*Body));
    Body->Header.Message = WudfMsg_CREATE_DEVICE_STACK;
    Body->DebugModeFlags = WudfReportedDebugMode(m_DebugModeFlags);
    Body->IsLegacyStack = m_IsLegacyStack;
    Body->MarshallersNeeded = RdWantsHidMarshaller(m_Pdo, m_HidMarshalling) ? 1 : 0;

    Reply = (PWUDFMESSAGE_CREATE_DEVICE_STACK_REPLY)Create->SendWait(RdSecondsToTimeout(HostTimeoutSeconds(FALSE)),
                                                                     &Status);
    if (Reply == NULL)
    {
        DPRINT1("WUDFRd: CREATE_DEVICE_STACK for %S got no reply (0x%lx)\n", m_Name, Status);
        RdFillProblem(&Problem, RdMapSendProblem(Status), WudfMsg_CREATE_DEVICE_STACK, Status);
        DisableDevice(&Problem);
        goto Exit;
    }

    Status = Reply->Header.NtStatus;
    m_CreateDeviceStackStatus = Status;
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Host refused a device stack for %S (0x%lx)\n", m_Name, Status);
        goto Exit;
    }

    m_DevnodeContext = Reply->DevnodeContext;

    CloseBody = (PWUDFMESSAGE_CLOSE_DEVICE_STACK)Close->Body(sizeof(*CloseBody));
    RtlZeroMemory(CloseBody, sizeof(*CloseBody));
    CloseBody->Header.Message = WudfMsg_CLOSE_DEVICE_STACK;
    CloseBody->DevnodeContext = m_DevnodeContext;
    m_CloseDeviceStack = Close;
    Close = NULL;

    DPRINT1("WUDFRd: Host created device stack %p for %S\n", m_DevnodeContext, m_Name);

Exit:
    if (Create != NULL)
        delete Create;

    if (Close != NULL)
        delete Close;

    return Status;
}

NTSTATUS
ReflectorFdo::PrepareToSendAddDevice(VOID)
{
    PWSTR Name;

    Name = RdCreateUniqueName(RD_MANAGER_CONTROL_PREFIX);
    if (Name == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    m_Ctrl = new RdCtrlDevice(m_Driver, Name, m_Pdo, m_LowerDevice, m_Process->ProcessId());
    ExFreePoolWithTag(Name, RD_POOL_TAG);

    if (m_Ctrl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (!NT_SUCCESS(m_Ctrl->Status()))
    {
        DPRINT1("WUDFRd: Control device for %S failed (0x%lx)\n", m_Name, m_Ctrl->Status());
        m_Ctrl->MarkForDelete();
        delete m_Ctrl;
        m_Ctrl = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    m_Ctrl->SetFdo(this);
    return STATUS_SUCCESS;
}

/* The host writes one record per module back into the ADD_DEVICE section */
ULONG
ReflectorFdo::AddDeviceReplyDataSize(VOID)
{
    PLIST_ENTRY Entry;
    PRD_MODULE Module;
    ULONG64 Total = 0;

    for (Entry = m_Modules.Flink; Entry != &m_Modules; Entry = Entry->Flink)
    {
        Module = CONTAINING_RECORD(Entry, RD_MODULE, Link);
        Total += WUDF_MODULE_RECORD_HEADER + (ULONG64)Module->ImageNameCb;
    }

    /* An overflow counts as nothing to load */
    if (Total > MAXULONG)
        return 0;

    return (ULONG)Total;
}

/**
 * @brief Takes the minor versions and symbol info the host found in the loaded modules.
 */
NTSTATUS
ReflectorFdo::ReadModuleRecords(
    _In_ KmLpcRequest *Request,
    _In_ const WUDFMESSAGE_ADD_DEVICE_REPLY *Reply)
{
    PWUDF_MODULE_RECORD Record;
    PLIST_ENTRY Entry;
    PRD_MODULE Module;
    PUCHAR Records;
    ULONG Consumed = Reply->BufferBytesConsumed;
    ULONG Offset = 0;
    ULONG NameCb;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Consumed == 0)
        return STATUS_INVALID_DEVICE_STATE;

    if (Request->ReplyDataLength() < Consumed)
        return STATUS_INTERNAL_ERROR;

    Records = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, Consumed, RD_POOL_TAG);
    if (Records == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Request->ReadData(Records, Consumed, 0);

    while (Offset < Consumed)
    {
        Record = (PWUDF_MODULE_RECORD)(Records + Offset);

        if (Consumed - Offset < WUDF_MODULE_RECORD_HEADER ||
            Record->RecordCb < WUDF_MODULE_RECORD_HEADER ||
            Record->RecordCb > Consumed - Offset)
        {
            Status = STATUS_INVALID_DEVICE_STATE;
            break;
        }

        Offset += Record->RecordCb;
        NameCb = Record->RecordCb - WUDF_MODULE_RECORD_HEADER;

        for (Entry = m_Modules.Flink; Entry != &m_Modules; Entry = Entry->Flink)
        {
            Module = CONTAINING_RECORD(Entry, RD_MODULE, Link);
            if (Module->ImageNameCb != NameCb)
                continue;

            if (_wcsnicmp(Record->ImageName, Module->ImageName, NameCb / sizeof(WCHAR)) != 0)
                continue;

            if (Record->PdbAge != 0 && !m_IsLegacyStack && !Module->HasPdbInfo)
            {
                Module->PdbInfo.Age = Record->PdbAge;
                Module->PdbInfo.Sig = Record->PdbSignature;
                Module->HasPdbInfo = TRUE;
            }

            if (Module->MinorVersion != Record->MinorVersion)
            {
                DPRINT1("WUDFRd: %S runs as minor version %lu, registry says %lu\n",
                        Module->ImageName,
                        Record->MinorVersion,
                        Module->MinorVersion);
                Module->MinorVersion = Record->MinorVersion;
            }

            break;
        }
    }

    ExFreePoolWithTag(Records, RD_POOL_TAG);
    return Status;
}

VOID
ReflectorFdo::ApplyAddDeviceReply(
    _In_ const WUDFMESSAGE_ADD_DEVICE_REPLY *Reply)
{
    ULONG Threshold;

    m_DeferBufferRetrieval = (Reply->DeferBufferRetrieval != 0);
    m_DirectIoForReadWrite = (Reply->DirectIoForReadWrite != 0);
    m_DirectIoForIoctl = (Reply->DirectIoForIoctl != 0);
    m_PowerPolicyOwner = (Reply->PowerPolicyOwner != 0);

    if (!m_IsLegacyStack)
    {
        /* Whole pages only, and never below the default */
        Threshold = Reply->DirectTransferThreshold;
        if (Threshold == 0)
        {
            m_DirectThreshold = RD_MIN_DIRECT_THRESHOLD;
        }
        else
        {
            Threshold = (Threshold + RD_THRESHOLD_GRANULARITY - 1) & ~(RD_THRESHOLD_GRANULARITY - 1);
            m_DirectThreshold = (Threshold < RD_MIN_DIRECT_THRESHOLD) ? RD_MIN_DIRECT_THRESHOLD : Threshold;
        }

        if (Reply->WudfxPdbInfo.Age != 0 && !m_HasWudfxPdb)
        {
            m_WudfxPdb = Reply->WudfxPdbInfo;
            m_HasWudfxPdb = TRUE;
        }

        if (Reply->WppPdbInfo.Age != 0 && !m_HasWppPdb)
        {
            m_WppPdb = Reply->WppPdbInfo;
            m_HasWppPdb = TRUE;
        }
    }

    WriteDiagnosticsDword(L"RetrievalMode", m_DeferBufferRetrieval);
    WriteDiagnosticsDword(L"RwTransferMode", m_DirectIoForReadWrite);
    WriteDiagnosticsDword(L"IoctlTransferMode", m_DirectIoForIoctl);
}

/**
 * @brief Hands the host the PDO and control device names; the host loads the drivers from here on.
 */
NTSTATUS
ReflectorFdo::SendAddDevice(VOID)
{
    PWUDFMESSAGE_ADD_DEVICE Body;
    PWUDFMESSAGE_ADD_DEVICE_REPLY Reply;
    KmLpcRequest *Request = NULL;
    KmLpcClient *Port = m_Process->Port(RdHostPortSystemEvent);
    SIZE_T RefCb[2] = { 0, 0 };
    PCWSTR Ref[2] = { NULL, NULL };
    SIZE_T PdoCb;
    SIZE_T CtrlCb;
    SIZE_T DataCb;
    SIZE_T Offset;
    ULONG ReplyDataCb;
    ULONG Index;
    WUDF_PROBLEM Problem;
    NTSTATUS Status;

    if (Port == NULL || m_Ctrl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlStringCbLengthW(m_Name, 0xFFFE, &PdoCb);
    if (!NT_SUCCESS(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlStringCbLengthW(m_Ctrl->Name(), 0xFFFE, &CtrlCb);
    if (!NT_SUCCESS(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    PdoCb += sizeof(WCHAR);
    CtrlCb += sizeof(WCHAR);
    DataCb = PdoCb + CtrlCb;

    /* The host gets the reference strings without their leading backslash */
    for (Index = 0; Index < RTL_NUMBER_OF(Ref); Index++)
    {
        if (m_Ctrl->ReferenceString(Index) == NULL)
            continue;

        Ref[Index] = m_Ctrl->ReferenceString(Index) + 1;
        Status = RtlStringCbLengthW(Ref[Index], 0xFFFF, &RefCb[Index]);
        if (!NT_SUCCESS(Status))
            return STATUS_INSUFFICIENT_RESOURCES;

        RefCb[Index] += sizeof(WCHAR);
        DataCb += RefCb[Index];
    }

    ReplyDataCb = AddDeviceReplyDataSize();
    if (ReplyDataCb == 0)
    {
        DPRINT1("WUDFRd: %S has no drivers to load\n", m_Name);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = KmLpcRequest::Create(Port, sizeof(*Body), sizeof(*Reply), DataCb, ReplyDataCb, TRUE, &Request);
    if (!NT_SUCCESS(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    Body = (PWUDFMESSAGE_ADD_DEVICE)Request->Body(sizeof(*Body));
    RtlZeroMemory(Body, sizeof(*Body));
    Body->Header.Message = WudfMsg_ADD_DEVICE;
    Body->PdoNameOffset = 0;
    Body->AttachDeviceNameOffset = (ULONG)PdoCb;
    Body->DeviceObjectPointer = m_DeviceObject;
    Body->DevnodeContext = m_DevnodeContext;

    Request->CopyData(m_Name, PdoCb, 0);
    Request->CopyData(m_Ctrl->Name(), CtrlCb, PdoCb);

    Offset = PdoCb + CtrlCb;
    for (Index = 0; Index < RTL_NUMBER_OF(Ref); Index++)
    {
        if (Ref[Index] == NULL)
            continue;

        Body->InternalReferenceStringValid[Index] = TRUE;
        Body->InternalReferenceStringOffset[Index] = (ULONG)Offset;
        Request->CopyData(Ref[Index], RefCb[Index], Offset);
        Offset += RefCb[Index];
    }

    Reply = (PWUDFMESSAGE_ADD_DEVICE_REPLY)Request->SendWait(RdSecondsToTimeout(HostTimeoutSeconds(FALSE)), &Status);
    if (Reply == NULL)
    {
        DPRINT1("WUDFRd: ADD_DEVICE for %S got no reply (0x%lx)\n", m_Name, Status);
        RdFillProblem(&Problem, RdMapSendProblem(Status), WudfMsg_ADD_DEVICE, Status);
        DisableDevice(&Problem);
        goto Exit;
    }

    Status = Reply->Header.NtStatus;
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Host failed ADD_DEVICE for %S (0x%lx)\n", m_Name, Status);
        goto Exit;
    }

    if (!m_IsLegacyStack && Reply->LoadedModuleCount != m_ModuleCount)
    {
        DPRINT1("WUDFRd: Host loaded %lu modules for %S, expected %lu\n",
                Reply->LoadedModuleCount,
                m_Name,
                m_ModuleCount);
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Exit;
    }

    /* Missing module details only cost diagnostics */
    Status = ReadModuleRecords(Request, Reply);
    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: Module records for %S unreadable (0x%lx)\n", m_Name, Status);

    /* The HID interface arrives with the HID package; until then the request is only noted */
    if (Reply->EnableHidInterface)
        DPRINT1("WUDFRd: %S asked for the HID interface\n", m_Name);

    ApplyAddDeviceReply(Reply);
    Status = STATUS_SUCCESS;

    DPRINT1("WUDFRd: ADD_DEVICE for %S done: control %S, %lu modules, threshold 0x%lx\n",
            m_Name,
            m_Ctrl->Name(),
            Reply->LoadedModuleCount,
            m_DirectThreshold);

Exit:
    delete Request;
    return Status;
}

/**
 * @brief Sends the prebuilt CLOSE_DEVICE_STACK once; a disabled device skips the host.
 */
NTSTATUS
ReflectorFdo::SendCloseDeviceStack(VOID)
{
    PWUDFMESSAGE_REPLY_HEADER Reply;
    KmLpcRequest *Close;
    WUDF_PROBLEM Problem;
    NTSTATUS Status = STATUS_SUCCESS;

    Close = (KmLpcRequest *)InterlockedExchangePointer((PVOID *)&m_CloseDeviceStack, NULL);
    if (Close == NULL)
        return STATUS_UNSUCCESSFUL;

    if (!IsDisabled())
    {
        Reply = Close->SendWait(RdSecondsToTimeout(HostTimeoutSeconds(FALSE)), &Status);
        if (Reply == NULL)
        {
            RdFillProblem(&Problem, RdMapSendProblem(Status), WudfMsg_CLOSE_DEVICE_STACK, Status);
            DisableDevice(&Problem);
        }
        else
        {
            Status = Reply->NtStatus;
            DPRINT1("WUDFRd: Host closed device stack of %S (0x%lx)\n", m_Name, Status);
        }
    }

    delete Close;
    return Status;
}

/**
 * @brief Undoes whatever the host already did for an AddDevice that failed half way.
 */
VOID
ReflectorFdo::SendTeardownOnAddDeviceFailure(
    _In_ BOOLEAN CreateSent,
    _In_ BOOLEAN OpenSent)
{
    if (CreateSent)
        SendCloseDeviceStack();

    if (OpenSent)
        SendCloseProcess();
}
