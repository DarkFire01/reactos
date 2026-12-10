/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC connection setup: connect, accept and refuse
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/**
 * @brief Check that the server process may be connected to under a caller supplied descriptor.
 */
static
NTSTATUS
NTAPI
AlpcpCheckServerDescriptor(
    _In_ PEPROCESS Process,
    _In_ PSECURITY_DESCRIPTOR Descriptor,
    _In_ KPROCESSOR_MODE AccessMode)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    ACCESS_MASK Granted = 0;
    NTSTATUS AccessStatus;
    BOOLEAN Allowed;

    SeCaptureSubjectContextEx(NULL, Process, &Subject);
    Allowed = SeAccessCheck(Descriptor,
                            &Subject,
                            FALSE,
                            MAXIMUM_ALLOWED,
                            0,
                            NULL,
                            &AlpcPortObjectType->TypeInfo.GenericMapping,
                            AccessMode,
                            &Granted,
                            &AccessStatus);
    SeReleaseSubjectContext(&Subject);

    if (!Allowed || !(Granted & PORT_CONNECT))
        return STATUS_SERVER_SID_MISMATCH;

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
AlpcpCheckConnectionSecurity(
    _In_ PALPC_PORT ConnectionPort,
    _In_opt_ PSID RequiredServerSid,
    _In_opt_ PSECURITY_DESCRIPTOR ServerSecurityRequirements,
    _In_ KPROCESSOR_MODE AccessMode)
{
    PEPROCESS Owner = ConnectionPort->OwnerProcess;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!RequiredServerSid && !ServerSecurityRequirements)
        return STATUS_SUCCESS;

    if (!Owner)
        return STATUS_SERVER_SID_MISMATCH;

    if (RequiredServerSid)
        Status = AlpcpCheckProcessUserSid(Owner, RequiredServerSid);

    if (NT_SUCCESS(Status) && ServerSecurityRequirements)
        Status = AlpcpCheckServerDescriptor(Owner, ServerSecurityRequirements, AccessMode);

    return Status;
}

/**
 * @brief Build the client port of a new connection. Consumes the connection port reference.
 */
static
NTSTATUS
NTAPI
AlpcpCreateClientPort(
    _In_ PALPC_PORT ConnectionPort,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES Attributes,
    _In_ ULONG Flags,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPC_PORT *ClientPort,
    _Out_ PHANDLE ClientHandle)
{
    PALPC_COMMUNICATION_INFO Info;
    PALPC_PORT Port;
    HANDLE Handle;
    NTSTATUS Status;

    Status = AlpcpCreatePortObject(PreviousMode,
                                   ObjectAttributes,
                                   ALPCP_CLIENT_PORT,
                                   Attributes && (Attributes->Flags & ALPC_PORFLG_WAITABLE_PORT),
                                   &Port);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(ConnectionPort);
        return Status;
    }

    Port->u1.s1.ConnectionPending = TRUE;

    Info = AlpcpAllocateCommunicationInfo();
    if (!Info)
    {
        ObDereferenceObject(ConnectionPort);
        ObDereferenceObject(Port);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The linked communication info now owns the connection port reference */
    Info->ConnectionPort = ConnectionPort;
    Info->ClientCommunicationPort = Port;
    AlpcpAcquireLock();
    InsertTailList(&ConnectionPort->CommunicationInfo->CommunicationList, &Info->CommunicationList);
    AlpcpReleaseLock();
    Port->CommunicationInfo = Info;

    Status = AlpcpSetPortAttributes(Port, Attributes, ConnectionPort);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Port);
        return Status;
    }

    if (Flags & ALPCP_CONNECT_RETURN_CONTEXT)
        Port->u1.s1.ReturnExtendedInfo = TRUE;

    if (Port->PortAttributes.SecurityQos.ContextTrackingMode == SECURITY_DYNAMIC_TRACKING)
    {
        Port->u1.s1.DynamicSecurity = TRUE;
    }
    else
    {
        Status = SeCreateClientSecurity(PsGetCurrentThread(),
                                        &Port->PortAttributes.SecurityQos,
                                        FALSE,
                                        &Port->StaticSecurity);
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(Port);
            return Status;
        }
    }

    AlpcpSetOwnerProcess(Port);

    /* Keep a reference for the caller across the insert */
    ObReferenceObject(Port);
    Status = ObInsertObject(Port, NULL, PORT_ALL_ACCESS, 0, NULL, &Handle);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Port);
        return Status;
    }

    Port->PortContext = Handle;
    *ClientPort = Port;
    *ClientHandle = Handle;
    return STATUS_SUCCESS;
}

/**
 * @brief Queue the connection request on the connection port.
 */
static
NTSTATUS
NTAPI
AlpcpSendConnectionRequest(
    _In_ PALPC_PORT Port,
    _Inout_ PALPCP_CAPTURED_MESSAGE Captured,
    _Inout_ PALPCP_SEND_ATTRIBUTES Attributes,
    _In_ ULONG Flags,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_opt_ PALPCP_WAIT_BLOCK WaitBlock,
    _Out_ PKALPC_MESSAGE *Request)
{
    PALPC_COMMUNICATION_INFO Info = Port->CommunicationInfo;
    PALPC_PORT ConnectionPort = Info->ConnectionPort, CallbackPort = NULL;
    ALPCP_SEND_ATTRIBUTES OldAttributes;
    PKALPC_MESSAGE Message;
    LIST_ENTRY FreeList;
    USHORT Type = LPC_CONNECTION_REQUEST;
    NTSTATUS Status;

    if (PreviousMode == KernelMode)
        Type |= Captured->Header.u2.s2.Type & 0x8000;

    Status = AlpcpAllocateMessage(&Message);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = AlpcpChargeMessageQuota(Message);
    if (NT_SUCCESS(Status))
        Status = AlpcpChargeMessageData(Message, Captured->Header.u1.s1.DataLength);
    if (!NT_SUCCESS(Status))
    {
        AlpcpDiscardNewMessage(Message);
        return Status;
    }

    AlpcpSetMessageData(Message, Captured);
    Message->PortMessage.u1.s1.DataLength = Captured->Header.u1.s1.DataLength;
    Message->PortMessage.u1.s1.TotalLength = ALPCP_HEADER_LENGTH + Captured->Header.u1.s1.DataLength;
    Message->PortMessage.u2.s2.Type = Type | LPC_CONTINUATION_REQUIRED;
    Message->PortMessage.u2.s2.DataInfoOffset = 0;
    Message->PortMessage.ClientId = PsGetCurrentThread()->Cid;

    AlpcpWriteContextAttribute(Attributes,
                               Port,
                               Message->PortMessage.MessageId,
                               Message->PortMessage.CallbackId);

    AlpcpDeliverSendView(ConnectionPort, Attributes);

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();

    AlpcpInstallAttributes(Message, Attributes, &OldAttributes);

    if (ConnectionPort->u1.s1.Disconnected)
    {
        Status = STATUS_PORT_DISCONNECTED;
    }
    else if (Message->PortMessage.u1.s1.TotalLength > ConnectionPort->PortAttributes.MaxMessageLength)
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else if (WaitBlock && PsIsThreadTerminating(PsGetCurrentThread()))
    {
        Status = STATUS_UNSUCCESSFUL;
    }
    else
    {
        ObReferenceObject(Port);
        Message->OwnerPort = Port;
        Message->SequenceNo = ++ConnectionPort->SequenceNo;
        Message->MessageAttributes.PortContext = NULL;
        InterlockedIncrement(&Info->ReferenceCount);
        Message->CommunicationInfo = Info;
        Message->ConnectionPort = ConnectionPort;

        if (WaitBlock)
        {
            Message->WaitingThread = PsGetCurrentThread();
            Message->WaitBlock = WaitBlock;
        }

        CallbackPort = AlpcpQueueMessage(ConnectionPort, Message, Flags & 0xFFFF0000, &FreeList);
        *Request = Message;
        Status = STATUS_SUCCESS;
    }

    if (!NT_SUCCESS(Status))
        AlpcpRetireMessage(Message, &FreeList);

    AlpcpReleaseLock();
    AlpcpSignalPort(CallbackPort, Flags & 0xFFFF0000);
    AlpcpReleaseSendAttributes(&OldAttributes);
    AlpcpFreeMessageList(&FreeList);
    return Status;
}

/**
 * @brief Run a connection request from the client side. Consumes the connection port reference.
 */
static
NTSTATUS
NTAPI
AlpcpConnect(
    _Out_ PHANDLE PortHandle,
    _In_ PALPC_PORT ConnectionPort,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES Attributes,
    _In_ ULONG Flags,
    _In_opt_ PSID RequiredServerSid,
    _In_opt_ PSECURITY_DESCRIPTOR ServerSecurityRequirements,
    _Inout_opt_ PPORT_MESSAGE ConnectionMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _In_ SIZE_T BufferSize,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES InMessageAttributes,
    _In_opt_ PLARGE_INTEGER Timeout,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    ALPCP_SEND_ATTRIBUTES SendAttributes;
    ALPCP_CAPTURED_MESSAGE Captured;
    ALPCP_WAIT_BLOCK WaitBlock;
    PKALPC_MESSAGE Request, Reply;
    LIST_ENTRY FreeList;
    PALPC_PORT Port;
    HANDLE Handle;
    KPROCESSOR_MODE WaitMode;
    BOOLEAN Sync = (Flags & ALPC_SYNC_CONNECTION) != 0;
    ULONG Required;
    NTSTATUS Status;

    if (ConnectionPort->u1.s1.Type != ALPCP_CONNECTION_PORT)
    {
        ObDereferenceObject(ConnectionPort);
        return STATUS_INVALID_PORT_HANDLE;
    }

    Status = AlpcpCheckConnectionSecurity(ConnectionPort,
                                          RequiredServerSid,
                                          ServerSecurityRequirements,
                                          PreviousMode);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(ConnectionPort);
        return Status;
    }

    Status = AlpcpCreateClientPort(ConnectionPort, ObjectAttributes, Attributes, Flags, PreviousMode, &Port, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ConnectionMessage)
    {
        Status = AlpcpCaptureMessage(ConnectionMessage, PreviousMode, &Captured);
    }
    else
    {
        RtlZeroMemory(&Captured, sizeof(Captured));
        Captured.Header.u1.s1.TotalLength = ALPCP_HEADER_LENGTH;
    }

    if (NT_SUCCESS(Status))
    {
        Status = AlpcpCaptureAttributes(Port, FALSE, Flags, OutMessageAttributes, PreviousMode, &SendAttributes);
        if (!NT_SUCCESS(Status))
            AlpcpReleaseCapturedMessage(&Captured);
    }

    if (NT_SUCCESS(Status))
    {
        KeInitializeEvent(&WaitBlock.Event, SynchronizationEvent, FALSE);
        InitializeListHead(&WaitBlock.WaitListEntry);
        WaitBlock.Message = NULL;
        WaitBlock.Signaled = FALSE;

        Status = AlpcpSendConnectionRequest(Port,
                                            &Captured,
                                            &SendAttributes,
                                            Flags,
                                            PreviousMode,
                                            Sync ? &WaitBlock : NULL,
                                            &Request);
        AlpcpReleaseSendAttributes(&SendAttributes);
        AlpcpReleaseCapturedMessage(&Captured);
    }

    if (NT_SUCCESS(Status) && Sync)
    {
        WaitMode = (Flags & ALPC_USER_WAIT_MODE) ? UserMode : PreviousMode;
        Status = AlpcpWaitForReply(&WaitBlock,
                                   Request,
                                   WaitMode,
                                   (Flags & ALPC_WAIT_IS_ALERTABLE) != 0,
                                   Timeout,
                                   &Reply);

        if (Status == STATUS_SUCCESS)
        {
            Required = ALPCP_HEADER_LENGTH + Reply->PortMessage.u1.s1.DataLength;
            if (BufferLength && (Required > BufferSize))
            {
                _SEH2_TRY
                {
                    *BufferLength = Required;
                    Status = STATUS_BUFFER_TOO_SMALL;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    Status = _SEH2_GetExceptionCode();
                }
                _SEH2_END;
            }
            else
            {
                Status = AlpcpCopyMessageOut(Port,
                                             Reply,
                                             ConnectionMessage,
                                             BufferLength,
                                             InMessageAttributes,
                                             PreviousMode);
            }

            InitializeListHead(&FreeList);
            AlpcpAcquireLock();
            AlpcpRetireMessage(Reply, &FreeList);
            AlpcpReleaseLock();
            AlpcpFreeMessageList(&FreeList);
        }
        else if (!NT_SUCCESS(Status) && Port->u1.s1.ConnectionRefused)
        {
            Status = STATUS_PORT_CONNECTION_REFUSED;
        }
    }

    _SEH2_TRY
    {
        if (Status == STATUS_SUCCESS)
            *PortHandle = Handle;
        else if ((Status == STATUS_PORT_CONNECTION_REFUSED) && Port->u1.s1.ReturnExtendedInfo)
            *PortHandle = Port->PortContext;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ObDereferenceObject(Port);
    if (Status != STATUS_SUCCESS)
        ObCloseHandle(Handle, PreviousMode);

    return Status;
}

/**
 * @brief Capture what both connect entry points take from the caller.
 */
static
NTSTATUS
NTAPI
AlpcpCaptureConnectParameters(
    _In_ PHANDLE PortHandle,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _Inout_opt_ PSIZE_T BufferLength,
    _In_opt_ PLARGE_INTEGER Timeout,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPC_PORT_ATTRIBUTES CapturedAttributes,
    _Out_ PSIZE_T BufferSize,
    _Out_ PLARGE_INTEGER CapturedTimeout)
{
    *BufferSize = 0;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            ProbeForWriteHandle(PortHandle);
            if (PortAttributes)
                ProbeForRead(PortAttributes, sizeof(*PortAttributes), sizeof(ULONG));
            if (BufferLength)
                ProbeForWrite(BufferLength, sizeof(*BufferLength), sizeof(ULONG));
            if (Timeout)
                ProbeForRead(Timeout, sizeof(*Timeout), sizeof(ULONG));
        }

        if (PortAttributes)
            *CapturedAttributes = *PortAttributes;
        if (BufferLength)
            *BufferSize = *BufferLength;
        if (Timeout)
            *CapturedTimeout = *Timeout;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtAlpcConnectPort(
    _Out_ PHANDLE PortHandle,
    _In_ PUNICODE_STRING PortName,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _In_ ULONG Flags,
    _In_opt_ PSID RequiredServerSid,
    _Inout_updates_bytes_to_opt_(*BufferLength, *BufferLength) PPORT_MESSAGE ConnectionMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES InMessageAttributes,
    _In_opt_ PLARGE_INTEGER Timeout)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ALPC_PORT_ATTRIBUTES CapturedAttributes;
    LARGE_INTEGER CapturedTimeout;
    PALPC_PORT ConnectionPort;
    PSID CapturedSid = NULL;
    SIZE_T BufferSize;
    NTSTATUS Status;

    PAGED_CODE();

    Flags &= 0xFFFF0000;
    if (Flags & ALPC_MSGFLG_RELEASE_MESSAGE)
        return STATUS_INVALID_PARAMETER;

    Status = AlpcpCaptureConnectParameters(PortHandle,
                                           PortAttributes,
                                           BufferLength,
                                           Timeout,
                                           PreviousMode,
                                           &CapturedAttributes,
                                           &BufferSize,
                                           &CapturedTimeout);
    if (!NT_SUCCESS(Status))
        return Status;

    if (RequiredServerSid)
    {
        Status = SepCaptureSid(RequiredServerSid, PreviousMode, PagedPool, FALSE, &CapturedSid);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = ObReferenceObjectByName(PortName,
                                     0,
                                     NULL,
                                     PORT_CONNECT,
                                     AlpcPortObjectType,
                                     PreviousMode,
                                     NULL,
                                     (PVOID*)&ConnectionPort);
    if (NT_SUCCESS(Status))
    {
        Status = AlpcpConnect(PortHandle,
                              ConnectionPort,
                              ObjectAttributes,
                              PortAttributes ? &CapturedAttributes : NULL,
                              Flags,
                              CapturedSid,
                              NULL,
                              ConnectionMessage,
                              BufferLength,
                              BufferSize,
                              OutMessageAttributes,
                              InMessageAttributes,
                              Timeout ? &CapturedTimeout : NULL,
                              PreviousMode);
    }

    if (CapturedSid)
        SepReleaseSid(CapturedSid, PreviousMode, FALSE);

    return Status;
}

NTSTATUS
NTAPI
NtAlpcConnectPortEx(
    _Out_ PHANDLE PortHandle,
    _In_ POBJECT_ATTRIBUTES ConnectionPortObjectAttributes,
    _In_opt_ POBJECT_ATTRIBUTES ClientPortObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _In_ ULONG Flags,
    _In_opt_ PSECURITY_DESCRIPTOR ServerSecurityRequirements,
    _Inout_updates_bytes_to_opt_(*BufferLength, *BufferLength) PPORT_MESSAGE ConnectionMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES InMessageAttributes,
    _In_opt_ PLARGE_INTEGER Timeout)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ALPC_PORT_ATTRIBUTES CapturedAttributes;
    LARGE_INTEGER CapturedTimeout;
    PSECURITY_DESCRIPTOR CapturedDescriptor = NULL;
    PALPC_PORT ConnectionPort;
    HANDLE ConnectionHandle;
    SIZE_T BufferSize;
    NTSTATUS Status;

    PAGED_CODE();

    Flags &= 0xFFFF0000;
    if (Flags & ALPC_MSGFLG_RELEASE_MESSAGE)
        return STATUS_INVALID_PARAMETER;

    Status = AlpcpCaptureConnectParameters(PortHandle,
                                           PortAttributes,
                                           BufferLength,
                                           Timeout,
                                           PreviousMode,
                                           &CapturedAttributes,
                                           &BufferSize,
                                           &CapturedTimeout);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ServerSecurityRequirements)
    {
        Status = SeCaptureSecurityDescriptor(ServerSecurityRequirements,
                                             PreviousMode,
                                             PagedPool,
                                             FALSE,
                                             &CapturedDescriptor);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    /* Open by attributes so a root directory works, then keep only the reference */
    Status = ObOpenObjectByName(ConnectionPortObjectAttributes,
                                AlpcPortObjectType,
                                PreviousMode,
                                NULL,
                                PORT_CONNECT,
                                NULL,
                                &ConnectionHandle);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(ConnectionHandle,
                                           PORT_CONNECT,
                                           AlpcPortObjectType,
                                           PreviousMode,
                                           (PVOID*)&ConnectionPort,
                                           NULL);
        ObCloseHandle(ConnectionHandle, PreviousMode);
    }

    if (NT_SUCCESS(Status))
    {
        Status = AlpcpConnect(PortHandle,
                              ConnectionPort,
                              ClientPortObjectAttributes,
                              PortAttributes ? &CapturedAttributes : NULL,
                              Flags,
                              NULL,
                              CapturedDescriptor,
                              ConnectionMessage,
                              BufferLength,
                              BufferSize,
                              OutMessageAttributes,
                              InMessageAttributes,
                              Timeout ? &CapturedTimeout : NULL,
                              PreviousMode);
    }

    if (CapturedDescriptor)
        SeReleaseSecurityDescriptor(CapturedDescriptor, PreviousMode, FALSE);

    return Status;
}

/**
 * @brief Check a connection request against the accepting connection port.
 *
 * Runs under the ALPC lock. A refusal is completed here.
 */
static
NTSTATUS
NTAPI
AlpcpValidateConnectionRequest(
    _In_ PALPC_PORT ConnectionPort,
    _In_ PPORT_MESSAGE Header,
    _In_ BOOLEAN AcceptConnection,
    _In_opt_ PVOID PortContext,
    _Inout_ PLIST_ENTRY FreeList,
    _Out_ PKALPC_MESSAGE *Request)
{
    PKALPC_MESSAGE Message;
    PALPC_PORT Client;
    USHORT DataLength = Header->u1.s1.DataLength;
    NTSTATUS Status;

    Status = AlpcpLookupMessage(ConnectionPort, Header->MessageId, Header->CallbackId, &Message);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Message->u1.s1.Canceled)
    {
        AlpcpCancelMessage(Message, FreeList);
        return STATUS_REQUEST_CANCELED;
    }

    if ((Message->PortMessage.u2.s2.Type & 0xFF) != LPC_CONNECTION_REQUEST)
        return STATUS_REPLY_MESSAGE_MISMATCH;

    if (((ULONG)DataLength + ALPCP_HEADER_LENGTH > MAXUSHORT) ||
        (Header->u1.s1.TotalLength != DataLength + ALPCP_HEADER_LENGTH))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Client = Message->OwnerPort;
    if (Client->u1.s1.Disconnected)
    {
        AlpcpCancelMessage(Message, FreeList);
        return STATUS_PORT_DISCONNECTED;
    }

    if (!(ConnectionPort->PortAttributes.Flags & ALPC_PORFLG_SYSTEM_PROCESS) &&
        (PsGetCurrentProcess() != ConnectionPort->OwnerProcess))
    {
        return STATUS_REPLY_MESSAGE_MISMATCH;
    }

    if (!AcceptConnection)
    {
        Client->u1.s1.ConnectionRefused = TRUE;
        if (Client->u1.s1.ReturnExtendedInfo)
            Client->PortContext = PortContext;

        AlpcpCancelMessage(Message, FreeList);
        return STATUS_SUCCESS;
    }

    *Request = Message;
    return STATUS_SUCCESS;
}

/**
 * @brief Allocate the LPC_PORT_CLOSED message a connection sends when one side closes.
 */
static
NTSTATUS
NTAPI
AlpcpAllocateCloseMessage(
    _Out_ PKALPC_MESSAGE *CloseMessage)
{
    PKALPC_MESSAGE Message;
    LIST_ENTRY FreeList;
    NTSTATUS Status;

    Status = AlpcpAllocateMessage(&Message);
    if (!NT_SUCCESS(Status))
        return Status;

    Message->ExtensionBuffer = ExAllocatePoolZero(PagedPool, sizeof(LONGLONG), TAG_ALPC_DATA);
    if (!Message->ExtensionBuffer)
    {
        InitializeListHead(&FreeList);
        AlpcpAcquireLock();
        AlpcpRetireMessage(Message, &FreeList);
        AlpcpReleaseLock();
        AlpcpFreeMessageList(&FreeList);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Message->ExtensionBufferSize = sizeof(LONGLONG);
    *CloseMessage = Message;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtAlpcAcceptConnectPort(
    _Out_ PHANDLE PortHandle,
    _In_ HANDLE ConnectionPortHandle,
    _In_ ULONG Flags,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _In_opt_ PVOID PortContext,
    _In_ PPORT_MESSAGE ConnectionRequest,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ConnectionMessageAttributes,
    _In_ BOOLEAN AcceptConnection)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ALPC_PORT_ATTRIBUTES CapturedAttributes;
    PALPC_PORT_ATTRIBUTES Attributes = NULL;
    ALPCP_SEND_ATTRIBUTES ReplyAttributes, OldAttributes;
    ALPCP_CAPTURED_MESSAGE Captured;
    PORT_MESSAGE Header;
    PALPC_PORT ConnectionPort, Client = NULL, Port = NULL, OldOwner = NULL, CallbackPort = NULL;
    PALPC_COMMUNICATION_INFO Info = NULL;
    PKALPC_MESSAGE Request = NULL, CloseMessage = NULL;
    LIST_ENTRY FreeList;
    HANDLE Handle = NULL;
    ULONG CallbackId = 0;
    NTSTATUS Status;

    PAGED_CODE();

    RtlZeroMemory(&ReplyAttributes, sizeof(ReplyAttributes));
    RtlZeroMemory(&OldAttributes, sizeof(OldAttributes));

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            if (AcceptConnection)
                ProbeForWriteHandle(PortHandle);
            ProbeForRead(ConnectionRequest, sizeof(*ConnectionRequest), sizeof(ULONG));
            if (PortAttributes)
                ProbeForRead(PortAttributes, sizeof(*PortAttributes), sizeof(ULONG));
        }

        Header = *ConnectionRequest;
        if (PortAttributes)
        {
            CapturedAttributes = *PortAttributes;
            Attributes = &CapturedAttributes;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!Header.MessageId)
        return STATUS_REPLY_MESSAGE_MISMATCH;

    if (!ConnectionPortHandle)
        return STATUS_INVALID_CONNECTION;

    Status = ObReferenceObjectByHandle(ConnectionPortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&ConnectionPort,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeListHead(&FreeList);
    AlpcpAcquireLock();
    Status = AlpcpValidateConnectionRequest(ConnectionPort,
                                            &Header,
                                            AcceptConnection,
                                            PortContext,
                                            &FreeList,
                                            &Request);
    if (NT_SUCCESS(Status) && Request)
    {
        Client = Request->OwnerPort;
        ObReferenceObject(Client);
        Info = Client->CommunicationInfo;
        InterlockedIncrement(&Info->ReferenceCount);
    }
    AlpcpReleaseLock();
    AlpcpFreeMessageList(&FreeList);

    if (!NT_SUCCESS(Status) || !Request)
        goto Done;

    /* Build the server end outside the lock, then recheck the request before replying */
    Status = AlpcpCaptureMessage(ConnectionRequest, PreviousMode, &Captured);
    if (!NT_SUCCESS(Status))
        goto Done;

    Captured.Header.u2.s2.Type = LPC_CONNECTION_REPLY;
    Captured.Header.u2.s2.DataInfoOffset = 0;

    Status = AlpcpCreatePortObject(PreviousMode, ObjectAttributes, ALPCP_SERVER_PORT, FALSE, &Port);
    if (NT_SUCCESS(Status))
    {
        Status = AlpcpSetPortAttributes(Port, Attributes, ConnectionPort);
        if (NT_SUCCESS(Status))
            Status = AlpcpAllocateCloseMessage(&CloseMessage);
    }

    if (!NT_SUCCESS(Status))
    {
        AlpcpReleaseCapturedMessage(&Captured);
        goto Done;
    }

    AlpcpSetOwnerProcess(Port);
    Port->CommunicationInfo = Info;
    Info = NULL;

    ObReferenceObject(Port);
    Status = ObInsertObject(Port, NULL, PORT_ALL_ACCESS, 0, NULL, &Handle);
    if (!NT_SUCCESS(Status))
    {
        Handle = NULL;
        AlpcpReleaseCapturedMessage(&Captured);
        goto Done;
    }

    Port->PortContext = PortContext ? PortContext : Handle;

    _SEH2_TRY
    {
        *PortHandle = Handle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Reply attributes belong to the new server port */
    if (NT_SUCCESS(Status))
    {
        Status = AlpcpCaptureAttributes(Port,
                                        TRUE,
                                        Flags,
                                        ConnectionMessageAttributes,
                                        PreviousMode,
                                        &ReplyAttributes);
    }

    if (NT_SUCCESS(Status))
    {
        /* The reply view is mapped for the client that asked */
        AlpcpDeliverSendView(Client, &ReplyAttributes);

        AlpcpAcquireLock();
        Status = AlpcpLookupMessage(ConnectionPort, Header.MessageId, Header.CallbackId, &Request);
        if (NT_SUCCESS(Status) && Request->u1.s1.Canceled)
        {
            AlpcpCancelMessage(Request, &FreeList);
            Status = STATUS_REQUEST_CANCELED;
        }
        else if (NT_SUCCESS(Status) && (Request->OwnerPort != Client))
        {
            Status = STATUS_REPLY_MESSAGE_MISMATCH;
        }

        if (NT_SUCCESS(Status))
        {
            Port->CommunicationInfo->ServerCommunicationPort = Port;
            Client->TargetQueuePort = ConnectionPort;
            Client->TargetSequencePort = Port;
            Port->TargetQueuePort = Client;
            Port->TargetSequencePort = Client;

            if (!Port->CommunicationInfo->CloseMessage)
            {
                Port->CommunicationInfo->CloseMessage = CloseMessage;
                CloseMessage = NULL;
            }

            CallbackId = Request->PortMessage.CallbackId;
            AlpcpInstallAttributes(Request, &ReplyAttributes, &OldAttributes);
            Status = AlpcpDeliverReply(Request,
                                       Port,
                                       &Captured,
                                       TRUE,
                                       NULL,
                                       ALPCP_DISPATCH_DEFERRED_SIGNAL,
                                       &FreeList,
                                       &OldOwner,
                                       &CallbackPort);
        }

        AlpcpReleaseLock();
        AlpcpSignalPort(CallbackPort, ALPCP_DISPATCH_DEFERRED_SIGNAL);

        if (NT_SUCCESS(Status))
            AlpcpWriteContextAttribute(&ReplyAttributes, Port, Header.MessageId, CallbackId);
    }

    AlpcpReleaseCapturedMessage(&Captured);

Done:
    if (CloseMessage)
    {
        AlpcpAcquireLock();
        AlpcpRetireMessage(CloseMessage, &FreeList);
        AlpcpReleaseLock();
    }

    AlpcpReleaseSendAttributes(&ReplyAttributes);
    AlpcpReleaseSendAttributes(&OldAttributes);
    AlpcpFreeMessageList(&FreeList);

    if (OldOwner)
        ObDereferenceObject(OldOwner);
    if (Port)
        ObDereferenceObject(Port);
    if (Handle && !NT_SUCCESS(Status))
        ObCloseHandle(Handle, PreviousMode);
    if (Info)
        AlpcpDereferenceCommunicationInfo(Info);
    if (Client)
        ObDereferenceObject(Client);

    ObDereferenceObject(ConnectionPort);
    return Status;
}
