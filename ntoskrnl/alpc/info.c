/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC message queries, sender access and port settings
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* PORT_MESSAGE type bit that marks the 32 bit header layout */
#define ALPCP_MSGTYPE_HEADER32          0x1000

/* Size of the 32 bit PORT_MESSAGE header */
#define ALPCP_HEADER32_LENGTH           0x18

/* NtAlpcOpenSender* flag pair that selects the 32 bit header layout */
#define ALPCP_OPEN_HEADER32_MASK        0xC0000000
#define ALPCP_OPEN_HEADER32             0x80000000

/* Largest port information block NtAlpcSetInformation copies from user mode */
#define ALPCP_SET_INFO_MAX              0x48

/* AlpcPortInformation may only carry these flag bits */
#define ALPCP_SET_FLAGS_VALID           0x03FF0000

/* Completion list limits */
#define ALPCP_LIST_MIN_SIZE             0x4000
#define ALPCP_LIST_MAX_SIZE             0x40000000
#define ALPCP_LIST_ATTRIBUTES_VALID     0xAA000000

/** @brief 32 bit layout of ALPC_PORT_COMPLETION_LIST_INFORMATION. */
typedef struct _ALPCP_COMPLETION_LIST_INFO32
{
    ULONG Buffer;
    ULONG Size;
    ULONG ConcurrencyCount;
    ULONG AttributeFlags;
} ALPCP_COMPLETION_LIST_INFO32, *PALPCP_COMPLETION_LIST_INFO32;

/**
 * @brief Read MessageId and CallbackId from a caller header in either layout. Raises on a bad buffer.
 */
static
VOID
NTAPI
AlpcpReadMessageIds(
    _In_ PPORT_MESSAGE Header,
    _In_ BOOLEAN Header32,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PULONG MessageId,
    _Out_ PULONG CallbackId)
{
    PULONG Packed = (PULONG)Header;

    if (Header32)
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(Header, ALPCP_HEADER32_LENGTH, sizeof(ULONG));

        *MessageId = Packed[4];
        *CallbackId = Packed[5];
        return;
    }

    if (PreviousMode != KernelMode)
        ProbeForRead(Header, sizeof(*Header), sizeof(ULONG));

    *MessageId = Header->MessageId;
    *CallbackId = Header->CallbackId;
}

/* NtAlpcQueryInformationMessage */

/**
 * @brief Find the token behind a message and take a reference. Takes the lock itself.
 */
static
NTSTATUS
NTAPI
AlpcpGetMessageToken(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Out_ PACCESS_TOKEN *Token)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    PKALPC_MESSAGE Message;
    PETHREAD Waiter = NULL;
    NTSTATUS Status;

    *Token = NULL;

    AlpcpAcquireLock();
    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (NT_SUCCESS(Status) && !Message->OwnerPort)
        Status = STATUS_REQUEST_CANCELED;
    if (NT_SUCCESS(Status))
        Status = AlpcpReferenceMessageToken(Port, Message, Token, &Waiter, &Qos);
    AlpcpReleaseLock();

    if (NT_SUCCESS(Status))
        Status = AlpcpResolveMessageToken(Token, Waiter, &Qos);

    return Status;
}

static
NTSTATUS
NTAPI
AlpcpQuerySidMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Out_writes_bytes_to_opt_(Length, *ReturnLength) PVOID Information,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength)
{
    PTOKEN_USER User;
    PACCESS_TOKEN Token;
    ULONG SidLength;
    NTSTATUS Status;

    Status = AlpcpGetMessageToken(Port, MessageId, CallbackId, &Token);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = SeQueryInformationToken(Token, TokenUser, (PVOID*)&User);
    ObDereferenceObject(Token);
    if (!NT_SUCCESS(Status))
        return Status;

    SidLength = RtlLengthSid(User->User.Sid);

    _SEH2_TRY
    {
        if (ReturnLength)
            *ReturnLength = SidLength;

        if (SidLength <= Length)
            RtlCopyMemory(Information, User->User.Sid, SidLength);
        else
            Status = STATUS_BUFFER_TOO_SMALL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ExFreePool(User);
    return Status;
}

static
NTSTATUS
NTAPI
AlpcpQueryModifiedIdMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Out_writes_bytes_to_opt_(Length, *ReturnLength) PVOID Information,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength)
{
    TOKEN_CONTROL Control;
    PACCESS_TOKEN Token;
    NTSTATUS Status = STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(&Control, sizeof(Control));

    if (Length >= sizeof(LUID))
    {
        Status = AlpcpGetMessageToken(Port, MessageId, CallbackId, &Token);
        if (!NT_SUCCESS(Status))
            return Status;

        SeGetTokenControlInformation(Token, &Control);
        ObDereferenceObject(Token);
    }

    _SEH2_TRY
    {
        if (ReturnLength)
            *ReturnLength = sizeof(LUID);

        if (NT_SUCCESS(Status))
            *(PLUID)Information = Control.ModifiedId;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief Duplicate one handle of a multihandle message into the port owner. The handles stay on the message.
 */
static
NTSTATUS
NTAPI
AlpcpQueryHandleMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Inout_updates_bytes_to_opt_(Length, *ReturnLength) PVOID Information,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength)
{
    PALPC_MESSAGE_HANDLE_INFORMATION Output = Information;
    ALPC_MESSAGE_HANDLE_INFORMATION Local;
    ALPCP_HANDLE_ENTRY Entry;
    PALPCP_HANDLE_DATA Data;
    PKALPC_MESSAGE Message;
    PEPROCESS Owner = NULL;
    HANDLE Handle;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(&Local, sizeof(Local));
    RtlZeroMemory(&Entry, sizeof(Entry));

    if (Length != sizeof(Local))
        return STATUS_INFO_LENGTH_MISMATCH;

    _SEH2_TRY
    {
        Index = Output->Index;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    AlpcpAcquireLock();
    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (NT_SUCCESS(Status) && !Message->OwnerPort)
        Status = STATUS_REQUEST_CANCELED;

    if (NT_SUCCESS(Status))
    {
        Data = Message->MessageAttributes.HandleData;
        if (!Data || (Index >= Data->Count))
        {
            Status = STATUS_INVALID_HANDLE;
        }
        else if (!(Data->Entries[Index].ObjectTypeMask & Port->PortAttributes.DupObjectTypes))
        {
            Status = STATUS_OBJECT_TYPE_MISMATCH;
        }
        else if (!Port->OwnerProcess)
        {
            Status = STATUS_ACCESS_DENIED;
        }
        else
        {
            Entry = Data->Entries[Index];
            ObReferenceObject(Entry.Object);
            Owner = Port->OwnerProcess;
            ObReferenceObject(Owner);
        }
    }
    AlpcpReleaseLock();

    if (!NT_SUCCESS(Status))
        return Status;

    Status = AlpcpDuplicateHandleEntry(&Entry, Owner, &Handle);
    ObDereferenceObject(Entry.Object);
    ObDereferenceObject(Owner);
    if (!NT_SUCCESS(Status))
        return Status;

    Local.Index = Index;
    Local.Handle = HandleToUlong(Handle);
    Local.ObjectType = Entry.ObjectTypeMask;
    Local.GrantedAccess = Entry.TargetAccess;

    _SEH2_TRY
    {
        *Output = Local;
        if (ReturnLength)
            *ReturnLength = sizeof(Local);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
NTAPI
NtAlpcQueryInformationMessage(
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ALPC_MESSAGE_INFORMATION_CLASS MessageInformationClass,
    _Out_writes_bytes_to_opt_(Length, *ReturnLength) PVOID MessageInformation,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ULONG MessageId, CallbackId;
    BOOLEAN Header32, Direct = FALSE;
    PKALPC_MESSAGE Message;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(PortMessage, sizeof(ULONG) * 2, sizeof(ULONG));

        Header32 = (PortMessage->u2.s2.Type & ALPCP_MSGTYPE_HEADER32) != 0;
        AlpcpReadMessageIds(PortMessage, Header32, PreviousMode, &MessageId, &CallbackId);

        if (PreviousMode != KernelMode)
        {
            if (Length)
                ProbeForWrite(MessageInformation, Length, sizeof(ULONG));

            if (ReturnLength)
                ProbeForWrite(ReturnLength, sizeof(*ReturnLength), 1);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!MessageId)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       READ_CONTROL,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The message must exist and still have a sender before the class matters */
    AlpcpAcquireLock();
    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (NT_SUCCESS(Status) && !Message->OwnerPort)
        Status = STATUS_REQUEST_CANCELED;
    else if (NT_SUCCESS(Status))
        Direct = (Message->u1.s1.QueueType == ALPCP_QUEUE_DIRECT);
    AlpcpReleaseLock();

    if (!NT_SUCCESS(Status))
        goto Done;

    switch (MessageInformationClass)
    {
        case AlpcMessageSidInformation:
            Status = AlpcpQuerySidMessage(Port,
                                          MessageId,
                                          CallbackId,
                                          MessageInformation,
                                          Length,
                                          ReturnLength);
            break;

        case AlpcMessageTokenModifiedIdInformation:
            Status = AlpcpQueryModifiedIdMessage(Port,
                                                 MessageId,
                                                 CallbackId,
                                                 MessageInformation,
                                                 Length,
                                                 ReturnLength);
            break;

        case AlpcMessageDirectStatusInformation:
            /* Takes no buffer; the status is the answer */
            if (MessageInformation || Length || ReturnLength)
                Status = STATUS_INVALID_PARAMETER;
            else
                Status = Direct ? STATUS_SUCCESS : STATUS_PENDING;
            break;

        case AlpcMessageHandleInformation:
            Status = AlpcpQueryHandleMessage(Port,
                                             MessageId,
                                             CallbackId,
                                             MessageInformation,
                                             Length,
                                             ReturnLength);
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

Done:
    ObDereferenceObject(Port);
    return Status;
}

/* NtAlpcOpenSenderProcess and NtAlpcOpenSenderThread */

/**
 * @brief Capture the parts of a sender query: ids, client id and object attributes.
 */
static
NTSTATUS
NTAPI
AlpcpCaptureSenderQuery(
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ULONG Flags,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PULONG MessageId,
    _Out_ PULONG CallbackId,
    _Out_ PCLIENT_ID ClientId,
    _Out_ PULONG Attributes,
    _Out_ PBOOLEAN HasName)
{
    PULONG Packed = (PULONG)PortMessage;
    BOOLEAN Header32;

    /* Kernel callers always use the native layout */
    Header32 = (PreviousMode != KernelMode) &&
               ((Flags & ALPCP_OPEN_HEADER32_MASK) == ALPCP_OPEN_HEADER32);

    _SEH2_TRY
    {
        AlpcpReadMessageIds(PortMessage, Header32, PreviousMode, MessageId, CallbackId);

        if (Header32)
        {
            ClientId->UniqueProcess = ULongToHandle(Packed[2]);
            ClientId->UniqueThread = ULongToHandle(Packed[3]);
        }
        else
        {
            *ClientId = PortMessage->ClientId;
        }

        if (PreviousMode != KernelMode)
            ProbeForRead(ObjectAttributes, sizeof(*ObjectAttributes), sizeof(ULONG));

        *HasName = (ObjectAttributes->ObjectName != NULL);
        *Attributes = ObpValidateAttributes(ObjectAttributes->Attributes, PreviousMode);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

/**
 * @brief Open a process or thread the way NtOpenProcess and NtOpenThread do for a client id.
 */
static
NTSTATUS
NTAPI
AlpcpOpenSenderObject(
    _In_ PVOID Object,
    _In_ POBJECT_TYPE Type,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG Attributes,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PHANDLE Handle)
{
    AUX_ACCESS_DATA AuxData;
    ACCESS_STATE AccessState;
    NTSTATUS Status;

    Status = SeCreateAccessState(&AccessState, &AuxData, DesiredAccess, &Type->TypeInfo.GenericMapping);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A debugger gets whatever it asked for */
    if (SeSinglePrivilegeCheck(SeDebugPrivilege, PreviousMode))
    {
        if (AccessState.RemainingDesiredAccess & MAXIMUM_ALLOWED)
            AccessState.PreviouslyGrantedAccess |= (STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | 0xFFFF);
        else
            AccessState.PreviouslyGrantedAccess |= AccessState.RemainingDesiredAccess;

        AccessState.RemainingDesiredAccess = 0;
    }

    Status = ObOpenObjectByPointer(Object, Attributes, &AccessState, 0, Type, PreviousMode, Handle);
    SeDeleteAccessState(&AccessState);
    return Status;
}

/**
 * @brief Find the sender of a message for NtAlpcOpenSender*. Returns the thread or process referenced.
 */
static
NTSTATUS
NTAPI
AlpcpReferenceSender(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _In_ PCLIENT_ID ClientId,
    _In_ BOOLEAN WantThread,
    _Out_ PVOID *Object)
{
    PKALPC_MESSAGE Message;
    PETHREAD Waiter;
    PALPC_PORT Owner;
    PEPROCESS Process = NULL;
    NTSTATUS Status;

    *Object = NULL;

    AlpcpAcquireLock();

    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (!NT_SUCCESS(Status))
        goto Done;

    if (Message->u1.s1.Canceled)
    {
        Status = STATUS_REQUEST_CANCELED;
        goto Done;
    }

    /* A synchronous sender is still blocked in its send, so its identity is certain */
    Waiter = Message->WaitingThread;
    if (Waiter)
    {
        if ((Waiter->Cid.UniqueProcess != ClientId->UniqueProcess) ||
            (Waiter->Cid.UniqueThread != ClientId->UniqueThread))
        {
            Status = WantThread ? STATUS_ACCESS_DENIED : STATUS_INVALID_CID;
            goto Done;
        }

        if (WantThread)
        {
            ObReferenceObject(Waiter);
            *Object = Waiter;
        }
        else
        {
            Process = PsGetThreadProcess(Waiter);
            ObReferenceObject(Process);
            *Object = Process;
        }

        goto Done;
    }

    if (WantThread)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Done;
    }

    /* Otherwise only the process that owns the sending port can be named */
    Owner = Message->OwnerPort;
    if (!Owner)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (Owner->u1.s1.Closed)
    {
        Status = STATUS_PORT_DISCONNECTED;
    }
    else if (!Owner->OwnerProcess ||
             (PsGetProcessId(Owner->OwnerProcess) != ClientId->UniqueProcess))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else
    {
        Process = Owner->OwnerProcess;
        ObReferenceObject(Process);
        *Object = Process;
    }

Done:
    AlpcpReleaseLock();
    return Status;
}

static
NTSTATUS
NTAPI
AlpcpOpenSender(
    _Out_ PHANDLE SenderHandle,
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ULONG Flags,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ BOOLEAN WantThread)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ULONG MessageId, CallbackId, Attributes;
    CLIENT_ID ClientId;
    BOOLEAN HasName;
    PALPC_PORT Port;
    PVOID Object;
    HANDLE Handle;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       READ_CONTROL,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteHandle(SenderHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ObDereferenceObject(Port);
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    Status = AlpcpCaptureSenderQuery(PortMessage,
                                     Flags,
                                     ObjectAttributes,
                                     PreviousMode,
                                     &MessageId,
                                     &CallbackId,
                                     &ClientId,
                                     &Attributes,
                                     &HasName);
    if (NT_SUCCESS(Status))
        Status = AlpcpReferenceSender(Port, MessageId, CallbackId, &ClientId, WantThread, &Object);

    ObDereferenceObject(Port);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The client id names the object, so a name as well is a conflict */
    if (HasName)
    {
        Status = STATUS_INVALID_PARAMETER_MIX;
    }
    else
    {
        Status = AlpcpOpenSenderObject(Object,
                                       WantThread ? PsThreadType : PsProcessType,
                                       DesiredAccess,
                                       Attributes,
                                       PreviousMode,
                                       &Handle);
    }

    ObDereferenceObject(Object);

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            *SenderHandle = Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

NTSTATUS
NTAPI
NtAlpcOpenSenderProcess(
    _Out_ PHANDLE ProcessHandle,
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ULONG Flags,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes)
{
    PAGED_CODE();

    return AlpcpOpenSender(ProcessHandle,
                           PortHandle,
                           PortMessage,
                           Flags,
                           DesiredAccess,
                           ObjectAttributes,
                           FALSE);
}

NTSTATUS
NTAPI
NtAlpcOpenSenderThread(
    _Out_ PHANDLE ThreadHandle,
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ULONG Flags,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes)
{
    PAGED_CODE();

    return AlpcpOpenSender(ThreadHandle,
                           PortHandle,
                           PortMessage,
                           Flags,
                           DesiredAccess,
                           ObjectAttributes,
                           TRUE);
}

/* NtAlpcSetInformation */

/**
 * @brief Tie an I/O completion port to an ALPC port. Messages already queued get a packet each.
 */
static
NTSTATUS
NTAPI
AlpcpAssociateCompletionPort(
    _Inout_ PALPC_PORT Port,
    _In_ PALPC_PORT_ASSOCIATE_COMPLETION_PORT Information,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PVOID Completion;
    ULONG Count;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Information->CompletionPort)
        return STATUS_INVALID_PARAMETER;

    AlpcpAcquireLock();
    if (Port->CompletionPort)
        Status = STATUS_PORT_ALREADY_SET;
    else if (Port->u1.s1.HasCompletionList)
        Status = STATUS_NOT_SUPPORTED;
    AlpcpReleaseLock();

    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(Information->CompletionPort,
                                       IO_COMPLETION_MODIFY_STATE,
                                       IoCompletionType,
                                       PreviousMode,
                                       &Completion,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    AlpcpAcquireLock();
    if (Port->CompletionPort)
    {
        Status = STATUS_PORT_ALREADY_SET;
    }
    else
    {
        Port->CompletionPort = Completion;
        Port->CompletionKey = Information->CompletionKey;
        Completion = NULL;

        for (Count = Port->MainQueueLength; Count; Count--)
            IoSetIoCompletion(Port->CompletionPort, Port->CompletionKey, NULL, STATUS_SUCCESS, 0, FALSE);
    }
    AlpcpReleaseLock();

    if (Completion)
        ObDereferenceObject(Completion);

    return Status;
}

/**
 * @brief Check a completion list registration. kb keeps no completion lists, so a valid one is refused.
 */
static
NTSTATUS
NTAPI
AlpcpRegisterCompletionList(
    _In_ PALPC_PORT Port,
    _In_ PVOID Information,
    _In_ ULONG Length)
{
    PALPC_PORT_COMPLETION_LIST_INFORMATION Native = Information;
    PALPCP_COMPLETION_LIST_INFO32 Packed = Information;
    ULONG_PTR Buffer;
    ULONG Size, Concurrency, AttributeFlags;

    if (Port->u1.s1.Type != ALPCP_CONNECTION_PORT)
        return STATUS_INVALID_PARAMETER;

    if (Length == sizeof(*Native))
    {
        Buffer = (ULONG_PTR)Native->Buffer;
        Size = Native->Size;
        Concurrency = Native->ConcurrencyCount;
        AttributeFlags = Native->AttributeFlags;
    }
    else if (Length == sizeof(*Packed))
    {
        Buffer = Packed->Buffer;
        Size = Packed->Size;
        Concurrency = Packed->ConcurrencyCount;
        AttributeFlags = Packed->AttributeFlags;
    }
    else
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((Buffer & (PAGE_SIZE - 1)) ||
        (Size & (PAGE_SIZE - 1)) ||
        (Size < ALPCP_LIST_MIN_SIZE) ||
        (Size > ALPCP_LIST_MAX_SIZE) ||
        (AttributeFlags & ~ALPCP_LIST_ATTRIBUTES_VALID) ||
        !Concurrency)
    {
        return STATUS_INVALID_PARAMETER;
    }

    DPRINT1("ALPC completion lists are not supported\n");
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
NtAlpcSetInformation(
    _In_ HANDLE PortHandle,
    _In_ ALPC_PORT_INFORMATION_CLASS PortInformationClass,
    _In_reads_bytes_opt_(Length) PVOID PortInformation,
    _In_ ULONG Length)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PALPC_PORT_CALLBACK_INFORMATION Callback;
    PALPC_PORT_ATTRIBUTES Attributes;
    ULONGLONG Captured[ALPCP_SET_INFO_MAX / sizeof(ULONGLONG)];
    PVOID Information = PortInformation;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (!PortHandle)
        return STATUS_INVALID_PARAMETER;

    if (!PortInformation &&
        (PortInformationClass != AlpcUnregisterCompletionListInformation) &&
        (PortInformationClass != AlpcCompletionListRundownInformation))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((PreviousMode != KernelMode) && Length)
    {
        if (Length > sizeof(Captured))
            return STATUS_INFO_LENGTH_MISMATCH;

        _SEH2_TRY
        {
            ProbeForRead(PortInformation, Length, 1);
            RtlCopyMemory(Captured, PortInformation, Length);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        Information = Captured;
    }

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    switch (PortInformationClass)
    {
        case AlpcPortInformation:
            Attributes = Information;
            if (Length != sizeof(*Attributes))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
            }
            else if (Attributes->Flags & ~ALPCP_SET_FLAGS_VALID)
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            else
            {
                /* Only the accept requests bit is taken over */
                AlpcpAcquireLock();
                Port->PortAttributes.Flags &= ~ALPC_PORFLG_ALLOW_LPC_REQUESTS;
                Port->PortAttributes.Flags |= Attributes->Flags & ALPC_PORFLG_ALLOW_LPC_REQUESTS;
                AlpcpReleaseLock();
            }
            break;

        case AlpcAssociateCompletionPortInformation:
            if (Length != sizeof(ALPC_PORT_ASSOCIATE_COMPLETION_PORT))
                Status = STATUS_INFO_LENGTH_MISMATCH;
            else
                Status = AlpcpAssociateCompletionPort(Port, Information, PreviousMode);
            break;

        case AlpcMessageZoneInformation:
            /* Message zones are gone; the right size is accepted and ignored */
            if (Length != 2 * sizeof(PVOID))
                Status = STATUS_INVALID_PARAMETER;
            break;

        case AlpcRegisterCompletionListInformation:
            Status = AlpcpRegisterCompletionList(Port, Information, Length);
            break;

        case AlpcUnregisterCompletionListInformation:
            if (Length)
                Status = STATUS_INVALID_PARAMETER;
            break;

        case AlpcAdjustCompletionListConcurrencyCountInformation:
            /* Without a completion list there is nothing to adjust */
            Status = STATUS_INVALID_PARAMETER;
            break;

        case AlpcRegisterCallbackInformation:
            if (PreviousMode != KernelMode)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            /* A second registration replaces the first without dropping it, as in Windows */
            Callback = Information;
            if (!Callback->Callback)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            ObReferenceObject(Callback->Callback);
            AlpcpAcquireLock();
            Port->CallbackObject = Callback->Callback;
            Port->CallbackContext = Callback->Context;
            AlpcpReleaseLock();
            break;

        case AlpcCompletionListRundownInformation:
            /* Length must be 0, and no port ever has a list to run down */
            Status = STATUS_INVALID_PARAMETER;
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    ObDereferenceObject(Port);
    return Status;
}
