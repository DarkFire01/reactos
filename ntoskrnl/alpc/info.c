/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC message queries, sender access and port settings
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>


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

        for (Count = Port->MainQueueLength; Count; Count -= 1)
            IoSetIoCompletion(Port->CompletionPort, Port->CompletionKey, NULL, STATUS_SUCCESS, 0, FALSE);
    }
    AlpcpReleaseLock();

    if (Completion)
        ObDereferenceObject(Completion);

    return Status;
}

/* Completion lists. Registered ranges are kept sorted by process and address. */

static LIST_ENTRY AlpcpCompletionListRanges = { &AlpcpCompletionListRanges, &AlpcpCompletionListRanges };

/**
 * @brief Record the user range of a new list. Fails when the process already has a list there.
 */
static
BOOLEAN
NTAPI
AlpcpInsertListRange(
    _Inout_ PALPC_COMPLETION_LIST List)
{
    PALPC_COMPLETION_LIST Current;
    PLIST_ENTRY Entry;

    AlpcpAcquireLock();

    for (Entry = AlpcpCompletionListRanges.Flink; Entry != &AlpcpCompletionListRanges; Entry = Entry->Flink)
    {
        Current = CONTAINING_RECORD(Entry, ALPC_COMPLETION_LIST, Entry);
        if ((ULONG_PTR)Current->OwnerProcess > (ULONG_PTR)List->OwnerProcess)
            break;

        if (Current->OwnerProcess != List->OwnerProcess)
            continue;

        if ((ULONG_PTR)Current->UserVa >= (ULONG_PTR)List->UserLimit)
            break;

        if ((ULONG_PTR)Current->UserLimit > (ULONG_PTR)List->UserVa)
        {
            AlpcpReleaseLock();
            return FALSE;
        }
    }

    /* Goes in front of the first range past it */
    InsertTailList(Entry, &List->Entry);

    AlpcpReleaseLock();
    return TRUE;
}

static
VOID
NTAPI
AlpcpRemoveListRange(
    _Inout_ PALPC_COMPLETION_LIST List)
{
    AlpcpAcquireLock();
    RemoveEntryList(&List->Entry);
    AlpcpReleaseLock();
}

C_ASSERT(FIELD_OFFSET(ALPC_COMPLETION_LIST_HEADER, State) == 0x40);
C_ASSERT(FIELD_OFFSET(ALPC_COMPLETION_LIST_HEADER, PostCount) == 0x80);
C_ASSERT(FIELD_OFFSET(ALPC_COMPLETION_LIST_HEADER, ReturnCount) == 0xC0);
C_ASSERT(FIELD_OFFSET(ALPC_COMPLETION_LIST_HEADER, UserLock) == 0x140);
C_ASSERT(FIELD_OFFSET(ALPC_COMPLETION_LIST_HEADER, EndMagic) == 0x148);

/**
 * @brief Attribute buffer size a 32 bit receiver needs for the given attribute flags.
 */
ULONG
NTAPI
AlpcpAttributeSize32(
    _In_ ULONG Flags)
{
    ULONG Size = 2 * sizeof(ULONG);

    if (Flags & ALPC_MESSAGE_SECURITY_ATTRIBUTE)
        Size += 3 * sizeof(ULONG);
    if (Flags & ALPC_MESSAGE_VIEW_ATTRIBUTE)
        Size += 4 * sizeof(ULONG);
    if (Flags & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
        Size += 5 * sizeof(ULONG);
    if (Flags & ALPC_MESSAGE_HANDLE_ATTRIBUTE)
        Size += 4 * sizeof(ULONG);
    if (Flags & ALPC_MESSAGE_TOKEN_ATTRIBUTE)
        Size += 3 * sizeof(ULONGLONG);
    if (Flags & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE)
        Size += sizeof(ULONGLONG);

    return Size;
}

/**
 * @brief Lay out a locked list buffer: header page, ring entries, block bitmap and data blocks.
 */
static
VOID
NTAPI
AlpcpFormatCompletionList(
    _Inout_ PALPC_COMPLETION_LIST List,
    _In_ ULONG Size)
{
    PALPC_COMPLETION_LIST_HEADER Header = List->SystemVa;
    ULONG ListBytes, BitmapBytes, Rest;

    RtlZeroMemory(Header, Size);
    Header->StartMagic = 0xDEADBEEFBAADF00DULL;
    Header->EndMagic = 0xBAADF00DDEADBEEFULL;

    /* Two ring entries per 64 byte block, one bitmap bit per data block */
    ListBytes = ROUND_TO_PAGES(2 * sizeof(ULONG) * (Size / 64));
    Rest = Size - ListBytes - PAGE_SIZE;
    BitmapBytes = ROUND_TO_PAGES(Rest / 512);

    List->TotalSize = Size;
    List->Header = Header;
    List->List = (PUCHAR)Header + PAGE_SIZE;
    List->ListSize = ListBytes;
    List->Bitmap = (PUCHAR)List->List + ListBytes;
    List->BitmapSize = BitmapBytes;
    List->BitmapLimit = (Rest / 64) - (BitmapBytes / 64);
    List->Data = (PUCHAR)List->Bitmap + BitmapBytes;
    List->DataSize = Rest - BitmapBytes;
    List->DataUserVa = (PUCHAR)List->UserVa + PAGE_SIZE + ListBytes + BitmapBytes;

    Header->TotalSize = Size;
    Header->ListOffset = PAGE_SIZE;
    Header->ListSize = ListBytes;
    Header->BitmapOffset = PAGE_SIZE + ListBytes;
    Header->BitmapSize = BitmapBytes;
    Header->DataOffset = PAGE_SIZE + ListBytes + BitmapBytes;
    Header->DataSize = Rest - BitmapBytes;
    Header->State.u1.s1.Head = 0xFFFFFF;
    Header->State.u1.s1.Tail = 0xFFFFFF;
    Header->State.u1.s1.ActiveThreadCount = 0;
    Header->AttributeFlags = List->AttributeFlags;
    Header->AttributeSize = List->AttributeSize;

    RtlFillMemory(List->List, ListBytes, 0xFF);
}

/* Posting into a list. The kernel is the only one setting bitmap bits and it does so under AlpcpLock. */

/**
 * @brief Find a run of clear bitmap bits in [FirstWord, EndWord). Runs may cross words.
 *
 * @return The first bit of the run, or MAXULONG.
 */
static
ULONG
NTAPI
AlpcpFindClearBits(
    _In_ volatile ULONG *Bitmap,
    _In_ ULONG FirstWord,
    _In_ ULONG EndWord,
    _In_ ULONG Count)
{
    ULONG Word, Bit, Value, Run = 0, Start = MAXULONG;

    for (Word = FirstWord; Word < EndWord; Word += 1)
    {
        Value = Bitmap[Word];
        for (Bit = 0; Bit < 32; Bit += 1)
        {
            if (Value & (1UL << Bit))
            {
                Run = 0;
                Start = MAXULONG;
                continue;
            }

            if (Start == MAXULONG)
                Start = (Word * 32) + Bit;

            Run += 1;
            if (Run == Count)
                return Start;
        }
    }

    return MAXULONG;
}

/**
 * @brief Set or clear a run of bitmap bits. The owner process clears bits concurrently.
 */
static
VOID
NTAPI
AlpcpMarkListBits(
    _Inout_ volatile LONG *Bitmap,
    _In_ ULONG Start,
    _In_ ULONG Count,
    _In_ BOOLEAN Set)
{
    ULONG Bit, Take;
    LONG Mask;

    while (Count)
    {
        Bit = Start % 32;
        Take = min(32 - Bit, Count);
        Mask = (Take == 32) ? (LONG)MAXULONG : (LONG)(((1UL << Take) - 1) << Bit);

        if (Set)
            InterlockedOr(&Bitmap[Start / 32], Mask);
        else
            InterlockedAnd(&Bitmap[Start / 32], ~Mask);

        Start += Take;
        Count -= Take;
    }
}

/**
 * @brief Take room for Count 64 byte blocks, starting at the hint and wrapping to 0 once.
 */
static
ULONG
NTAPI
AlpcpAllocateListBlocks(
    _Inout_ PALPC_COMPLETION_LIST List,
    _In_ ULONG Count)
{
    ULONG Hint, Start, EndWord = List->BitmapLimit / 32;

    Hint = (List->BitmapNextHint < List->BitmapLimit) ? (List->BitmapNextHint & ~31UL) : 0;

    Start = AlpcpFindClearBits(List->Bitmap, Hint / 32, EndWord, Count);
    if ((Start == MAXULONG) && Hint)
        Start = AlpcpFindClearBits(List->Bitmap, 0, Hint / 32, Count);

    if (Start == MAXULONG)
        return MAXULONG;

    AlpcpMarkListBits(List->Bitmap, Start, Count, TRUE);
    List->BitmapNextHint = Start + Count;
    return Start;
}

/**
 * @brief Append a data offset to the ring the owner process pops from.
 *
 * @param[out] Idle
 * The ring was empty and no worker thread was registered.
 *
 * @param[out] Workers
 * Registered worker threads at the time of the push.
 */
static
BOOLEAN
NTAPI
AlpcpPushListEntry(
    _Inout_ PALPC_COMPLETION_LIST List,
    _In_ ULONG Offset,
    _Out_ PBOOLEAN Idle,
    _Out_ PULONG Workers)
{
    PALPC_COMPLETION_LIST_HEADER Header = List->Header;
    volatile ULONG *Ring = List->List;
    ALPC_COMPLETION_LIST_STATE Old, New;
    ULONG Entries = (ULONG)(List->ListSize / sizeof(ULONG));
    ULONG Attempt, Next;

    for (Attempt = 0; Attempt < Entries; Attempt += 1)
    {
        Old.u1.Value = *(volatile ULONGLONG *)&Header->State.u1.Value;
        New = Old;

        if ((Old.u1.s1.Head == 0xFFFFFF) && (Old.u1.s1.Tail == 0xFFFFFF))
        {
            Ring[0] = Offset;
            New.u1.s1.Head = 0;
            New.u1.s1.Tail = 0;
            *Idle = (Old.u1.s1.ActiveThreadCount == 0);
        }
        else
        {
            if ((Old.u1.s1.Head >= Entries) || (Old.u1.s1.Tail >= Entries))
                return FALSE;

            /* One past the tail reaching the head means the ring is full */
            Next = (ULONG)((Old.u1.s1.Tail + 1) % Entries);
            if (Next == Old.u1.s1.Head)
                return FALSE;

            Ring[Next] = Offset;
            New.u1.s1.Tail = Next;
            *Idle = FALSE;
        }

        if (InterlockedCompareExchange64((volatile LONG64 *)&Header->State.u1.Value,
                                         (LONG64)New.u1.Value,
                                         (LONG64)Old.u1.Value) == (LONG64)Old.u1.Value)
        {
            *Workers = (ULONG)Old.u1.s1.ActiveThreadCount;
            return TRUE;
        }
    }

    return FALSE;
}

/**
 * @brief Copy the header and data of a message into a list block.
 *
 * @return Bytes written, which is where the attribute padding starts.
 */
static
ULONG
NTAPI
AlpcpCopyMessageToList(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _In_ BOOLEAN Wow64,
    _Out_ PUCHAR Block)
{
    PPORT_MESSAGE Source = &Message->PortMessage;
    PALPCP_PORT_MESSAGE32 Header32;
    PPORT_MESSAGE Header;
    ULONG Length = Source->u1.s1.DataLength;

    if (Wow64)
    {
        Header32 = (PALPCP_PORT_MESSAGE32)Block;
        Header32->DataLength = Source->u1.s1.DataLength;
        Header32->TotalLength = (USHORT)(Length + ALPCP_HEADER32_LENGTH);
        Header32->Type = Source->u2.s2.Type | ALPCP_MSGTYPE_HEADER32;
        Header32->DataInfoOffset = Source->u2.s2.DataInfoOffset ?
            (USHORT)(Source->u2.s2.DataInfoOffset - (ALPCP_HEADER_LENGTH - ALPCP_HEADER32_LENGTH)) : 0;
        Header32->UniqueProcess = PtrToUlong(Source->ClientId.UniqueProcess);
        Header32->UniqueThread = PtrToUlong(Source->ClientId.UniqueThread);
        Header32->MessageId = Source->MessageId;
        Header32->CallbackId = Source->CallbackId;
        if (Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE)
            Header32->Type &= ALPCP_TYPE_LPC_MASK;

        RtlCopyMemory(Block + ALPCP_HEADER32_LENGTH, AlpcpMessageData(Message), Length);
        return ALPCP_HEADER32_LENGTH + Length;
    }

    Header = (PPORT_MESSAGE)Block;
    *Header = *Source;
    if (Port->PortAttributes.Flags & ALPC_PORFLG_LPC_MODE)
        Header->u2.s2.Type &= ALPCP_TYPE_LPC_MASK;

    RtlCopyMemory(Block + ALPCP_HEADER_LENGTH, AlpcpMessageData(Message), Length);
    return Source->u1.s1.TotalLength;
}

/**
 * @brief Copy a new message into the completion list of its port. Caller holds the lock.
 *
 * The message goes to the PendingQueue when it needs an answer or keeps attributes; a plain
 * datagram is retired into FreeList.
 *
 * @param[out] Signal
 * A completion packet is due. FALSE when enough worker threads already run.
 *
 * @return TRUE when the message went into the list. FALSE leaves it to the main queue.
 */
BOOLEAN
NTAPI
AlpcpPostToCompletionList(
    _Inout_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList,
    _Out_ PBOOLEAN Signal)
{
    PALPC_COMPLETION_LIST List = Port->CompletionList;
    PKALPC_MESSAGE_ATTRIBUTES Attributes = &Message->MessageAttributes;
    PALPC_MESSAGE_ATTRIBUTES Exposed;
    ULONG Carried = 0, Size, Pad = 0, Blocks, Start, Written, Workers;
    USHORT TotalLength = Message->PortMessage.u1.s1.TotalLength;
    BOOLEAN Wow64, Idle;
    PUCHAR Block;

    *Signal = FALSE;

    if (!List || !Port->u1.s1.EnableCompletionList)
        return FALSE;

    if (Attributes->SecurityData)
        Carried |= ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    if (Attributes->View)
        Carried |= ALPC_MESSAGE_VIEW_ATTRIBUTE;
    if (Attributes->HandleData)
        Carried |= ALPC_MESSAGE_HANDLE_ATTRIBUTE;
    if (Attributes->WorkOnBehalfTicket)
        Carried |= ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE;

    /* The list must be able to report everything the message carries */
    if (Carried & ~List->AttributeFlags)
        return FALSE;

    if (((Message->PortMessage.u2.s2.Type & 0xFF) == LPC_PORT_CLOSED) &&
        !(List->AttributeFlags & ALPC_MESSAGE_CONTEXT_ATTRIBUTE))
    {
        return FALSE;
    }

    Wow64 = Port->u1.s1.Wow64CompletionList;
    Size = TotalLength;
    if (List->AttributeFlags)
    {
        Pad = ALIGN_UP_BY(TotalLength, Wow64 ? sizeof(ULONG) : sizeof(ULONGLONG)) - TotalLength;
        Size += Pad + List->AttributeSize;
    }
    if (Wow64)
        Size -= ALPCP_HEADER_LENGTH - ALPCP_HEADER32_LENGTH;

    Blocks = (Size + 63) / 64;
    Start = AlpcpAllocateListBlocks(List, Blocks);
    if (Start == MAXULONG)
        return FALSE;

    Block = (PUCHAR)List->Data + ((SIZE_T)Start * 64);
    Written = AlpcpCopyMessageToList(Port, Message, Wow64, Block);

    if (List->AttributeFlags)
    {
        Exposed = (PALPC_MESSAGE_ATTRIBUTES)(Block + Written + Pad);
        RtlZeroMemory(Exposed, List->AttributeSize);
        Exposed->AllocatedAttributes = List->AttributeFlags;
        AlpcpExposeListAttributes(Port, Message, Wow64, Exposed);
    }

    if (!AlpcpPushListEntry(List, Start * 64, &Idle, &Workers))
    {
        /* A full ring sends the message the regular way */
        AlpcpMarkListBits(List->Bitmap, Start, Blocks, FALSE);
        return FALSE;
    }

    InterlockedIncrement((volatile LONG *)&List->Header->PostCount);
    List->Header->LastMessageId = Message->PortMessage.MessageId;
    List->Header->LastCallbackId = Message->PortMessage.CallbackId;

    if (!Message->u1.s1.ReleaseMessage ||
        (Carried & (ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_VIEW_ATTRIBUTE | ALPC_MESSAGE_HANDLE_ATTRIBUTE)))
    {
        Message->PortMessage.u2.s2.Type |= LPC_CONTINUATION_REQUIRED;
        AlpcpInsertMessage(Port, Message, ALPCP_QUEUE_PENDING, FALSE);
    }
    else
    {
        Message->PortMessage.u2.s2.Type &= ~LPC_CONTINUATION_REQUIRED;
        AlpcpRetireMessage(Message, FreeList);
    }

    /* Enough running workers already pick up what was posted */
    *Signal = Idle || (Workers < List->ConcurrencyCount);
    return TRUE;
}

/**
 * @brief Release a list taken off its port. Called without the lock.
 */
VOID
NTAPI
AlpcpFreeCompletionList(
    _In_opt_ PALPC_COMPLETION_LIST List)
{
    if (!List)
        return;

    MmUnlockPages(List->Mdl);
    IoFreeMdl(List->Mdl);
    AlpcpRemoveListRange(List);
    ExFreePoolWithTag(List, TAG_ALPC_COMPLETION_LIST);
}

/**
 * @brief Take the list off a port. The caller frees it once the lock is gone.
 */
PALPC_COMPLETION_LIST
NTAPI
AlpcpDetachCompletionList(
    _Inout_ PALPC_PORT Port)
{
    PALPC_COMPLETION_LIST List = Port->CompletionList;

    Port->CompletionList = NULL;
    Port->u1.s1.HasCompletionList = FALSE;
    return List;
}

/**
 * @brief Lock a caller buffer as the completion list of a connection port.
 */
static
NTSTATUS
NTAPI
AlpcpInitializeCompletionList(
    _Inout_ PALPC_PORT Port,
    _In_ PVOID Buffer,
    _In_ ULONG Size,
    _In_ ULONG ConcurrencyCount,
    _In_ ULONG AttributeFlags,
    _In_ BOOLEAN Wow64,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PALPC_COMPLETION_LIST List;
    BOOLEAN Registered = FALSE, Locked = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    List = ExAllocatePoolZero(PagedPool, sizeof(*List), TAG_ALPC_COMPLETION_LIST);
    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;

    List->OwnerProcess = PsGetCurrentProcess();
    List->UserVa = Buffer;
    List->UserLimit = (PUCHAR)Buffer + Size;
    List->ConcurrencyCount = ConcurrencyCount;
    List->AttributeFlags = AttributeFlags;
    List->AttributeSize = Wow64 ? AlpcpAttributeSize32(AttributeFlags) : AlpcGetHeaderSize(AttributeFlags);

    if (!AlpcpInsertListRange(List))
    {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Cleanup;
    }
    Registered = TRUE;

    List->Mdl = IoAllocateMdl(Buffer, Size, FALSE, FALSE, NULL);
    if (!List->Mdl)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    _SEH2_TRY
    {
        MmProbeAndLockPages(List->Mdl, PreviousMode, IoModifyAccess);
        Locked = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        goto Cleanup;

    List->SystemVa = MmGetSystemAddressForMdlSafe(List->Mdl, NormalPagePriority | MdlMappingNoExecute);
    if (!List->SystemVa)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    AlpcpFormatCompletionList(List, Size);

    AlpcpAcquireLock();
    if (Port->CompletionList)
    {
        Status = STATUS_PORT_ALREADY_HAS_COMPLETION_LIST;
    }
    else if (Port->u1.s1.Closed)
    {
        Status = STATUS_PORT_CLOSED;
    }
    else
    {
        Port->CompletionList = List;
        Port->u1.s1.Wow64CompletionList = Wow64;
        Port->u1.s1.HasCompletionList = TRUE;
        Port->u1.s1.HadCompletionList = TRUE;
        Port->u1.s1.EnableCompletionList = TRUE;
        List = NULL;
    }
    AlpcpReleaseLock();

Cleanup:
    if (List)
    {
        if (Locked)
            MmUnlockPages(List->Mdl);
        if (List->Mdl)
            IoFreeMdl(List->Mdl);
        if (Registered)
            AlpcpRemoveListRange(List);
        ExFreePoolWithTag(List, TAG_ALPC_COMPLETION_LIST);
    }

    return Status;
}

/**
 * @brief Class 6: check a completion list registration and set the list up.
 */
static
NTSTATUS
NTAPI
AlpcpRegisterCompletionList(
    _Inout_ PALPC_PORT Port,
    _In_ PVOID Information,
    _In_ ULONG Length,
    _In_ KPROCESSOR_MODE PreviousMode)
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

    return AlpcpInitializeCompletionList(Port,
                                         (PVOID)Buffer,
                                         Size,
                                         Concurrency,
                                         AttributeFlags,
                                         Length == sizeof(*Packed),
                                         PreviousMode);
}

/**
 * @brief Class 8: set the number of threads the list wants woken. A raise posts the extra packets.
 */
static
NTSTATUS
NTAPI
AlpcpAdjustCompletionListConcurrency(
    _Inout_ PALPC_PORT Port,
    _In_ ULONG ConcurrencyCount)
{
    PALPC_COMPLETION_LIST List;
    ULONG Old;
    NTSTATUS Status = STATUS_SUCCESS;

    AlpcpAcquireLock();

    List = Port->CompletionList;
    if (!List)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        Old = List->ConcurrencyCount;
        List->ConcurrencyCount = ConcurrencyCount;

        /* Completion list packets carry an APC context of -1 */
        if (Port->CompletionPort)
        {
            for (; Old < ConcurrencyCount; Old += 1)
            {
                IoSetIoCompletion(Port->CompletionPort,
                                  Port->CompletionKey,
                                  (PVOID)(LONG_PTR)-1,
                                  STATUS_SUCCESS,
                                  0,
                                  FALSE);
            }
        }
    }

    AlpcpReleaseLock();
    return Status;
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
    PALPC_COMPLETION_LIST List;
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
            Status = AlpcpRegisterCompletionList(Port, Information, Length, PreviousMode);
            break;

        case AlpcUnregisterCompletionListInformation:
            if (Length)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            AlpcpAcquireLock();
            List = AlpcpDetachCompletionList(Port);
            AlpcpReleaseLock();
            AlpcpFreeCompletionList(List);
            break;

        case AlpcAdjustCompletionListConcurrencyCountInformation:
            if ((Length != sizeof(ULONG)) || !*(PULONG)Information)
                Status = STATUS_INVALID_PARAMETER;
            else
                Status = AlpcpAdjustCompletionListConcurrency(Port, *(PULONG)Information);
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
            if (Length)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            /* New messages stop going to the list */
            AlpcpAcquireLock();
            if (Port->CompletionList)
                Port->u1.s1.EnableCompletionList = FALSE;
            else
                Status = STATUS_INVALID_PARAMETER;
            AlpcpReleaseLock();
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    ObDereferenceObject(Port);
    return Status;
}
