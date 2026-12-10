/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC message attributes and client impersonation
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* Access bits no duplication may ask for */
#define ALPCP_ACCESS_RESERVED           0x0CE00000

#define ALPCP_GENERIC_RIGHTS            (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)

/* PORT_MESSAGE type bit that forbids impersonating the sender */
#define ALPCP_NO_IMPERSONATE            0x4000

/** @brief One entry of an indirect handle attribute array, as callers lay it out. */
typedef struct _ALPCP_INDIRECT_HANDLE
{
    ULONG Flags;
    ULONG Handle;
    ULONG ObjectType;
    ACCESS_MASK DesiredAccess;
} ALPCP_INDIRECT_HANDLE, *PALPCP_INDIRECT_HANDLE;

/**
 * @brief Find an attribute in a buffer from the allocated mask the kernel captured.
 */
static
PVOID
NTAPI
AlpcpAttributeAt(
    _In_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ ULONG Allocated,
    _In_ ULONG Attribute)
{
    ULONG Higher = Allocated & ~((Attribute << 1) - 1);

    return (PUCHAR)Buffer + AlpcGetHeaderSize(Higher);
}

/**
 * @brief Read the allocated mask once and probe the buffer. Raises on a bad buffer.
 */
ULONG
NTAPI
AlpcpProbeMessageAttributes(
    _In_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ BOOLEAN ForWrite,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    ULONG Allocated;
    ULONG Size;

    if (PreviousMode == KernelMode)
        return Buffer->AllocatedAttributes;

    ProbeForRead(Buffer, sizeof(ULONG), 1);
    Allocated = *(volatile ULONG *)&Buffer->AllocatedAttributes;
    Size = AlpcGetHeaderSize(Allocated);

    /* Security and context write back into the caller's buffer */
    if (ForWrite || (Allocated & ALPCP_MESSAGE_SECURE_ATTRIBUTES))
        ProbeForWrite(Buffer, Size, sizeof(PVOID));
    else if ((ULONG_PTR)Buffer & (sizeof(PVOID) - 1))
        ExRaiseDatatypeMisalignment();

    return Allocated;
}

/* Handle attribute */

static
ULONG
NTAPI
AlpcpObjectTypeMask(
    _In_ POBJECT_TYPE Type)
{
    if (Type == IoFileObjectType)
        return ALPCP_OBJECT_FILE;
    if (Type == PsThreadType)
        return ALPCP_OBJECT_THREAD;
    if (Type == ExSemaphoreObjectType)
        return ALPCP_OBJECT_SEMAPHORE;
    if (Type == ExEventObjectType)
        return ALPCP_OBJECT_EVENT;
    if (Type == PsProcessType)
        return ALPCP_OBJECT_PROCESS;
    if (Type == ExMutantObjectType)
        return ALPCP_OBJECT_MUTANT;
    if (Type == MmSectionObjectType)
        return ALPCP_OBJECT_SECTION;
    if (Type == CmpKeyObjectType)
        return ALPCP_OBJECT_KEY;
    if (Type == SeTokenObjectType)
        return ALPCP_OBJECT_TOKEN;
    if (Type == PsJobType)
        return ALPCP_OBJECT_JOB;

    return 0;
}

static
VOID
NTAPI
AlpcpFreeHandleData(
    _In_ PALPCP_HANDLE_DATA Data)
{
    ULONG Index;

    for (Index = 0; Index < Data->Count; Index++)
    {
        if (Data->Entries[Index].Object)
            ObDereferenceObject(Data->Entries[Index].Object);
    }

    ExFreePoolWithTag(Data, TAG_ALPC_HANDLE_DATA);
}

/**
 * @brief Reference one object for duplication and work out the access the copy gets.
 */
static
NTSTATUS
NTAPI
AlpcpCaptureHandleEntry(
    _In_ ULONG Flags,
    _In_ HANDLE Handle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPCP_HANDLE_ENTRY Entry)
{
    OBJECT_HANDLE_INFORMATION Info;
    POBJECT_TYPE Type;
    ACCESS_MASK Access;
    PVOID Object;
    NTSTATUS Status;

    if (!(Flags & ALPCP_HANDLE_SAME_ACCESS) && (DesiredAccess & ALPCP_ACCESS_RESERVED))
        return STATUS_ACCESS_DENIED;

    /* Kernel callers name handles of the system process, even as 32 bit values */
    if (PreviousMode == KernelMode)
        Handle = ObMarkHandleAsKernelHandle(Handle);

    Status = ObReferenceObjectByHandle(Handle, 0, NULL, PreviousMode, &Object, &Info);
    if (!NT_SUCCESS(Status))
        return Status;

    Type = OBJECT_TO_OBJECT_HEADER(Object)->Type;

    if (Flags & ALPCP_HANDLE_SAME_ACCESS)
    {
        Access = Info.GrantedAccess;
    }
    else
    {
        Access = DesiredAccess;
        if (Access & ALPCP_GENERIC_RIGHTS)
            RtlMapGenericMask(&Access, &Type->TypeInfo.GenericMapping);

        Access &= Type->TypeInfo.ValidAccessMask | ACCESS_SYSTEM_SECURITY;
        if (Access & ~Info.GrantedAccess)
        {
            ObDereferenceObject(Object);
            return STATUS_ACCESS_DENIED;
        }
    }

    Entry->ObjectTypeMask = AlpcpObjectTypeMask(Type);
    if (!(Entry->ObjectTypeMask & ALPCP_OBJECT_ALL))
    {
        ObDereferenceObject(Object);
        return STATUS_ACCESS_DENIED;
    }

    if (Flags & ALPCP_HANDLE_SAME_ATTRIBUTES)
        Entry->HandleAttributes = Info.HandleAttributes;
    else
        Entry->HandleAttributes = (Info.HandleAttributes & OBJ_AUDIT_OBJECT_CLOSE) |
                                  ((Flags & ALPCP_HANDLE_INHERIT) ? OBJ_INHERIT : 0);

    Entry->Object = Object;
    Entry->TargetAccess = Access;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
AlpcpCaptureHandleAttribute(
    _In_ PALPC_HANDLE_ATTR Attribute,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured)
{
    PALPCP_INDIRECT_HANDLE Array = NULL;
    PALPCP_HANDLE_DATA Data;
    ALPC_HANDLE_ATTR Local;
    ULONG Count = 1, Index;
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(Attribute, sizeof(*Attribute), 1);
        Local = *Attribute;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Local.Flags & ~ALPCP_HANDLE_FLAGS_VALID)
        return STATUS_INVALID_PARAMETER;

    if (Local.Flags & ALPCP_HANDLE_INDIRECT)
    {
        /* The count sits where ObjectType is for a single handle */
        Count = Local.ObjectType;
        if (Count > ALPCP_HANDLE_MAX_COUNT)
            return STATUS_LPC_HANDLE_COUNT_EXCEEDED;
        if (Count <= 1)
            return STATUS_INVALID_PARAMETER;

        Array = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*Array), TAG_ALPC_HANDLE_DATA);
        if (!Array)
            return STATUS_NO_MEMORY;

        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(Local.Handle, Count * sizeof(*Array), sizeof(ULONG));
            RtlCopyMemory(Array, Local.Handle, Count * sizeof(*Array));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        for (Index = 0; NT_SUCCESS(Status) && (Index < Count); Index++)
        {
            if (Array[Index].Flags & ~ALPCP_HANDLE_ENTRY_FLAGS_VALID)
                Status = STATUS_INVALID_PARAMETER;
        }

        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Array, TAG_ALPC_HANDLE_DATA);
            return Status;
        }
    }

    Data = ExAllocatePoolZero(PagedPool,
                              FIELD_OFFSET(ALPCP_HANDLE_DATA, Entries[Count]),
                              TAG_ALPC_HANDLE_DATA);
    if (!Data)
    {
        if (Array)
            ExFreePoolWithTag(Array, TAG_ALPC_HANDLE_DATA);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Index = 0; Index < Count; Index++)
    {
        if (Array)
        {
            Status = AlpcpCaptureHandleEntry(Array[Index].Flags,
                                             UlongToHandle(Array[Index].Handle),
                                             Array[Index].DesiredAccess,
                                             PreviousMode,
                                             &Data->Entries[Index]);
        }
        else
        {
            Status = AlpcpCaptureHandleEntry(Local.Flags,
                                             Local.Handle,
                                             Local.DesiredAccess,
                                             PreviousMode,
                                             &Data->Entries[Index]);
        }

        if (!NT_SUCCESS(Status))
            break;

        Data->Count = Index + 1;
    }

    if (Array)
        ExFreePoolWithTag(Array, TAG_ALPC_HANDLE_DATA);

    if (!NT_SUCCESS(Status))
    {
        AlpcpFreeHandleData(Data);
        return Status;
    }

    Captured->Attributes.HandleData = Data;
    return STATUS_SUCCESS;
}

/**
 * @brief Duplicate a captured object into a process.
 */
NTSTATUS
NTAPI
AlpcpDuplicateHandleEntry(
    _In_ PALPCP_HANDLE_ENTRY Entry,
    _In_ PEPROCESS Process,
    _Out_ PHANDLE Handle)
{
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;
    ULONG Attributes = Entry->HandleAttributes;
    NTSTATUS Status;

    if (Process == PsInitialSystemProcess)
    {
        Attributes |= OBJ_KERNEL_HANDLE;
    }
    else if (Process != PsGetCurrentProcess())
    {
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        Attached = TRUE;
    }

    Status = ObOpenObjectByPointer(Entry->Object,
                                   Attributes,
                                   NULL,
                                   Entry->TargetAccess,
                                   NULL,
                                   KernelMode,
                                   Handle);

    if (Attached)
        KeUnstackDetachProcess(&ApcState);

    return Status;
}

static
VOID
NTAPI
AlpcpExposeHandleAttribute(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _Out_ PALPC_HANDLE_ATTR Attribute,
    _Inout_ PULONG Valid)
{
    PALPCP_HANDLE_DATA Data = Message->MessageAttributes.HandleData;
    PALPC_PORT Connected = NULL, Target = Port;
    ALPC_HANDLE_ATTR Local;
    HANDLE Handle;
    BOOLEAN Keep = FALSE;
    NTSTATUS Status;

    if (!Data)
        return;

    RtlZeroMemory(&Local, sizeof(Local));

    /* A connection port answers for the server port of the sender's connection */
    if (Port->u1.s1.Type == ALPCP_CONNECTION_PORT)
    {
        Connected = Message->OwnerPort ? AlpcpReferenceConnectedPort(Message->OwnerPort) : NULL;
        Target = Connected;
    }

    if (!Target)
    {
        Status = STATUS_PORT_DISCONNECTED;
    }
    else if (!(Target->PortAttributes.Flags & ALPC_PORFLG_ALLOW_DUP_OBJECT))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (Target->PortAttributes.Flags & ALPC_PORFLG_ALLOW_MULTIHANDLE_ATTRIBUTE)
    {
        /* The handles stay on the message until the receiver asks for them */
        Local.Flags = ALPCP_HANDLE_INDIRECT;
        Local.ObjectType = Data->Count;
        Keep = TRUE;
        Status = STATUS_SUCCESS;
    }
    else if (Data->Count > 1)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (!(Data->Entries[0].ObjectTypeMask & Target->PortAttributes.DupObjectTypes))
    {
        Status = STATUS_OBJECT_TYPE_MISMATCH;
    }
    else
    {
        Status = AlpcpDuplicateHandleEntry(&Data->Entries[0], Target->OwnerProcess, &Handle);
        if (NT_SUCCESS(Status))
        {
            Local.Handle = Handle;
            Local.ObjectType = Data->Entries[0].ObjectTypeMask & Target->PortAttributes.DupObjectTypes;
            Local.DesiredAccess = Data->Entries[0].TargetAccess;
        }
    }

    if (Connected)
        ObDereferenceObject(Connected);

    if (!Keep)
    {
        Message->MessageAttributes.HandleData = NULL;
        AlpcpFreeHandleData(Data);
    }

    if (NT_SUCCESS(Status))
    {
        *Attribute = Local;
        *Valid |= ALPC_MESSAGE_HANDLE_ATTRIBUTE;
    }
}

/* Security attribute */

static
NTSTATUS
NTAPI
AlpcpCaptureSecurityAttribute(
    _In_ PALPC_PORT Port,
    _Inout_ PALPC_SECURITY_ATTR Attribute,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    PKALPC_SECURITY_DATA Context;
    PALPCP_RESOURCE Resource;
    ALPC_SECURITY_ATTR Local;
    ULONG Mode;
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        Local = *Attribute;
        if (Local.QoS)
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(Local.QoS, sizeof(Qos), sizeof(ULONG));
            Qos = *Local.QoS;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!Local.QoS)
        Qos = Port->PortAttributes.SecurityQos;

    Mode = Local.Flags & ALPCP_SECURITY_FLAGS_VALID;
    if ((Local.Flags & ~ALPCP_SECURITY_FLAGS_VALID) || (Mode == ALPCP_SECURITY_FLAGS_VALID))
        return STATUS_INVALID_PARAMETER;

    if (Local.ContextHandle == ALPCP_SECURITY_NEW_CONTEXT)
    {
        if (Mode & ALPCP_SECURITY_RELEASE)
            return STATUS_INVALID_HANDLE;

        Status = AlpcpCreateSecurityContext(Port,
                                            PsGetCurrentThread(),
                                            (Mode & ALPCP_SECURITY_CREATE_HANDLE) != 0,
                                            &Qos,
                                            &Context);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Mode & ALPCP_SECURITY_CREATE_HANDLE)
            Local.ContextHandle = Context->Resource.Handle;

        Captured->Attributes.SecurityData = Context;
    }
    else
    {
        Resource = AlpcpLookupResource(Port, Local.ContextHandle, ALPCP_RESOURCE_SECURITY);
        if (!Resource)
            return STATUS_INVALID_HANDLE;

        if (Resource->OwnerPort != Port)
        {
            AlpcpDereferenceResource(Resource);
            return STATUS_ACCESS_DENIED;
        }

        if (Mode & ALPCP_SECURITY_RELEASE)
        {
            /* Used one last time: the message goes without it */
            if (AlpcpDeleteResource(Resource))
                AlpcpDereferenceResource(Resource);
            AlpcpDereferenceResource(Resource);
        }
        else
        {
            Captured->Attributes.SecurityData = (PKALPC_SECURITY_DATA)Resource;
        }
    }

    _SEH2_TRY
    {
        Attribute->ContextHandle = Local.ContextHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/* View attribute */

static
NTSTATUS
NTAPI
AlpcpCaptureViewAttribute(
    _In_ PALPC_PORT Port,
    _In_ PALPC_DATA_VIEW_ATTR Attribute,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured)
{
    ALPC_DATA_VIEW_ATTR Local;
    PALPCP_RESOURCE Section;
    PKALPC_VIEW View;
    BOOLEAN Secure;
    NTSTATUS Status;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(Attribute, sizeof(*Attribute), 1);
        Local = *Attribute;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Local.Flags & ~ALPCP_VIEW_FLAGS_VALID)
        return STATUS_INVALID_PARAMETER;

    Captured->UnmapExisting = (Local.Flags & ALPCP_VIEW_UNMAP_EXISTING) != 0;

    /* No section only detaches whatever view the message had */
    if (!Local.SectionHandle)
        return STATUS_SUCCESS;

    if (!Local.ViewBase)
        return STATUS_INVALID_ADDRESS;

    Section = AlpcpLookupResource(Port, Local.SectionHandle, ALPCP_RESOURCE_SECTION);
    if (!Section)
        return STATUS_INVALID_HANDLE;

    View = AlpcpLocatePortView(Port, Local.ViewBase);
    if (!View || !View->Region || (&View->Region->Section->Resource != Section))
    {
        if (View)
            AlpcpDereferenceResource(&View->Resource);
        AlpcpDereferenceResource(Section);
        return STATUS_INVALID_ADDRESS;
    }

    Secure = (Local.Flags & ALPCP_VIEW_SECURE) && ((PKALPC_SECTION)Section)->u1.s1.Secure;
    Status = AlpcpPrepareViewForDelivery(View, Secure, (Local.Flags & ALPCP_VIEW_AUTO_RELEASE) != 0);
    AlpcpDereferenceResource(Section);

    if (!NT_SUCCESS(Status))
    {
        AlpcpDereferenceResource(&View->Resource);
        return Status;
    }

    Captured->Attributes.View = View;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
AlpcpExposeViewAttribute(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _Out_ PALPC_DATA_VIEW_ATTR Attribute,
    _Inout_ PULONG Valid)
{
    ALPC_DATA_VIEW_ATTR Local;
    PKALPC_VIEW View;

    UNREFERENCED_PARAMETER(Port);

    if (!Message->MessageAttributes.View)
        return;

    RtlZeroMemory(&Local, sizeof(Local));

    AlpcpAcquireLock();
    View = Message->MessageAttributes.View;
    Message->u1.s1.ViewAttributeRetrieved = TRUE;
    if (View->Region && View->Region->u1.s1.Secure)
        Local.Flags = ALPCP_VIEW_SECURE;
    Local.ViewBase = View->Address;
    Local.ViewSize = View->Size;
    AlpcpReleaseLock();

    *Attribute = Local;
    *Valid |= ALPC_MESSAGE_VIEW_ATTRIBUTE;
}

/* Context attribute */

static
NTSTATUS
NTAPI
AlpcpCaptureContextAttribute(
    _In_ PALPC_PORT Port,
    _In_ PALPC_CONTEXT_ATTR Attribute,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured)
{
    _SEH2_TRY
    {
        Captured->MessageContext = Attribute->MessageContext;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Each side of a connection keeps its own message context */
    Captured->ContextValid = TRUE;
    Captured->ClientSlot = (Port->u1.s1.Type == ALPCP_CLIENT_PORT);
    Captured->ContextBuffer = Attribute;
    return STATUS_SUCCESS;
}

VOID
NTAPI
AlpcpWriteContextAttribute(
    _In_ PALPCP_SEND_ATTRIBUTES Captured,
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId)
{
    PALPC_CONTEXT_ATTR Attribute = Captured->ContextBuffer;

    if (!Attribute)
        return;

    _SEH2_TRY
    {
        Attribute->PortContext = Port->PortContext;
        Attribute->Sequence = 0;
        Attribute->MessageId = MessageId;
        Attribute->CallbackId = CallbackId;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        NOTHING;
    }
    _SEH2_END;
}

/**
 * @brief Build the context a port sees for a message. A cancel notice reports the port it was posted for.
 */
VOID
NTAPI
AlpcpFillContextAttribute(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PALPC_CONTEXT_ATTR Context,
    _Out_ PBOOLEAN Valid)
{
    PKALPC_MESSAGE_ATTRIBUTES Attributes = &Message->MessageAttributes;

    if ((Message->CancelQueuePort == Port) || (Message->CancelSequencePort == Port))
    {
        Context->PortContext = Attributes->CancelPortContext;
        Context->Sequence = Message->CancelSequenceNo;
    }
    else
    {
        Context->PortContext = Attributes->PortContext;
        Context->Sequence = Message->SequenceNo;
    }

    if (Port->u1.s1.Type == ALPCP_CLIENT_PORT)
        Context->MessageContext = Attributes->ClientContext;
    else
        Context->MessageContext = Attributes->ServerContext;

    Context->MessageId = Message->PortMessage.MessageId;
    Context->CallbackId = Message->PortMessage.CallbackId;
    *Valid = (Context->PortContext != NULL);
}

/**
 * @brief Report only a context in a receive attribute buffer. Raises on a bad buffer.
 */
VOID
NTAPI
AlpcpExposeContextOnly(
    _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ PALPC_CONTEXT_ATTR Context,
    _In_ BOOLEAN Valid,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    ULONG Allocated;

    Allocated = AlpcpProbeMessageAttributes(Buffer, TRUE, PreviousMode);
    Buffer->ValidAttributes = 0;

    if (!(Allocated & ALPC_MESSAGE_CONTEXT_ATTRIBUTE))
        return;

    *(PALPC_CONTEXT_ATTR)AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_CONTEXT_ATTRIBUTE) = *Context;
    if (Valid)
        Buffer->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
}

static
VOID
NTAPI
AlpcpExposeContextAttribute(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PALPC_CONTEXT_ATTR Attribute,
    _Inout_ PULONG Valid)
{
    ALPC_CONTEXT_ATTR Context;
    BOOLEAN ContextValid;

    AlpcpFillContextAttribute(Port, Message, &Context, &ContextValid);
    *Attribute = Context;
    if (ContextValid)
        *Valid |= ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
}

/* Direct attribute */

static
NTSTATUS
NTAPI
AlpcpCaptureDirectAttribute(
    _In_ PALPC_DIRECT_ATTR Attribute,
    _In_ BOOLEAN ExistingMessage,
    _In_ ULONG Flags,
    _In_ ULONG Valid,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured)
{
    HANDLE Event;
    PVOID Object;
    NTSTATUS Status;

    /* Only a new request that carries a context may ask for a direct completion */
    if (ExistingMessage ||
        (Flags & ALPC_MSGFLG_RELEASE_MESSAGE) ||
        !(Valid & ALPC_MESSAGE_CONTEXT_ATTRIBUTE))
    {
        return STATUS_INVALID_PARAMETER;
    }

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(Attribute, sizeof(*Attribute), 1);
        Event = Attribute->Event;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (PreviousMode == KernelMode)
    {
        Captured->Attributes.DirectEvent = (PKEVENT)Event;
        return STATUS_SUCCESS;
    }

    Status = ObReferenceObjectByHandle(Event,
                                       EVENT_MODIFY_STATE,
                                       ExEventObjectType,
                                       UserMode,
                                       &Object,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Captured->Attributes.DirectEvent = Object;
    Captured->Attributes.DirectEventReferenced = TRUE;
    return STATUS_SUCCESS;
}

/* Token attribute */

static
ULONGLONG
NTAPI
AlpcpLuidToQuad(
    _In_ PLUID Luid)
{
    return ((ULONGLONG)(ULONG)Luid->HighPart << 32) | Luid->LowPart;
}

/**
 * @brief Find the token that speaks for the sender of a message. Caller holds the lock.
 * @return A referenced token, or for a dynamic client a referenced waiting thread to capture.
 */
NTSTATUS
NTAPI
AlpcpReferenceMessageToken(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PACCESS_TOKEN *Token,
    _Out_ PETHREAD *Waiter,
    _Out_ PSECURITY_QUALITY_OF_SERVICE Qos)
{
    PKALPC_SECURITY_DATA Security = Message->MessageAttributes.SecurityData;
    PALPC_PORT Client = Message->OwnerPort;

    *Token = NULL;
    *Waiter = NULL;

    if (Message->u1.s1.Canceled)
        return STATUS_REQUEST_CANCELED;

    if (Security)
    {
        if (Security->DynamicSecurity.SecurityQos.ImpersonationLevel < SecurityIdentification)
            return STATUS_ACCESS_DENIED;

        *Token = Security->DynamicSecurity.ClientToken;
    }
    else
    {
        /* Without a context only a connection request speaks for its client */
        if ((Port->u1.s1.Type != ALPCP_CONNECTION_PORT) ||
            !Client || (Client->u1.s1.Type != ALPCP_CLIENT_PORT))
        {
            return STATUS_ACCESS_DENIED;
        }

        if (Client->u1.s1.DynamicSecurity)
        {
            if (!Message->WaitingThread)
                return STATUS_ACCESS_DENIED;

            *Waiter = Message->WaitingThread;
            *Qos = Client->PortAttributes.SecurityQos;
            ObReferenceObject(*Waiter);
            return STATUS_SUCCESS;
        }

        *Token = Client->StaticSecurity.ClientToken;
    }

    if (!*Token)
        return STATUS_ACCESS_DENIED;

    ObReferenceObject(*Token);
    return STATUS_SUCCESS;
}

/**
 * @brief Finish AlpcpReferenceMessageToken without the lock. Consumes the waiter reference.
 */
NTSTATUS
NTAPI
AlpcpResolveMessageToken(
    _Inout_ PACCESS_TOKEN *Token,
    _In_opt_ PETHREAD Waiter,
    _In_ PSECURITY_QUALITY_OF_SERVICE Qos)
{
    SECURITY_CLIENT_CONTEXT Temporary;
    NTSTATUS Status;

    if (!Waiter)
        return STATUS_SUCCESS;

    Status = SeCreateClientSecurity(Waiter, Qos, FALSE, &Temporary);
    ObDereferenceObject(Waiter);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Temporary.ClientToken)
        Status = STATUS_ACCESS_DENIED;
    else
        ObReferenceObject(Temporary.ClientToken);

    *Token = Temporary.ClientToken;
    SeDeleteClientSecurity(&Temporary);
    return Status;
}

/**
 * @brief Read the ids of the token a message speaks for.
 *
 * @param[in] LockHeld
 * The caller already holds AlpcpLock.
 */
static
BOOLEAN
NTAPI
AlpcpQueryTokenAttribute(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _In_ BOOLEAN LockHeld,
    _Out_ PALPC_TOKEN_ATTR Attribute)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    PTOKEN_STATISTICS Statistics;
    PACCESS_TOKEN Token;
    PETHREAD Waiter;
    NTSTATUS Status;

    if (!LockHeld)
        AlpcpAcquireLock();
    Status = AlpcpReferenceMessageToken(Port, Message, &Token, &Waiter, &Qos);
    if (!LockHeld)
        AlpcpReleaseLock();

    if (NT_SUCCESS(Status))
        Status = AlpcpResolveMessageToken(&Token, Waiter, &Qos);

    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = SeQueryInformationToken(Token, TokenStatistics, (PVOID*)&Statistics);
    ObDereferenceObject(Token);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Attribute->TokenId = AlpcpLuidToQuad(&Statistics->TokenId);
    Attribute->AuthenticationId = AlpcpLuidToQuad(&Statistics->AuthenticationId);
    Attribute->ModifiedId = AlpcpLuidToQuad(&Statistics->ModifiedId);
    ExFreePool(Statistics);
    return TRUE;
}

static
VOID
NTAPI
AlpcpExposeTokenAttribute(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PALPC_TOKEN_ATTR Attribute,
    _Inout_ PULONG Valid)
{
    ALPC_TOKEN_ATTR Local;

    if (!AlpcpQueryTokenAttribute(Port, Message, FALSE, &Local))
        return;

    *Attribute = Local;
    *Valid |= ALPC_MESSAGE_TOKEN_ATTRIBUTE;
}

/* Capture, install, expose and release */

/* Work on behalf attribute */

/**
 * @brief Ticket of the thread a send works for.
 *
 * kb has no work on behalf threads and no energy estimation, which leaves every
 * sender with the 0 ticket Windows gives a thread outside both.
 */
static
ULONGLONG
AlpcpCaptureWorkOnBehalfTicket(VOID)
{
    return 0;
}

/**
 * @brief Report the ticket of a connection request that is still live.
 */
static
VOID
NTAPI
AlpcpExposeWorkOnBehalfAttribute(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PALPC_WORK_ON_BEHALF_ATTR Attribute,
    _Inout_ PULONG Valid)
{
    PALPC_PORT Requester = Message->OwnerPort;

    if (Message->u1.s1.Canceled || (Port->u1.s1.Type != ALPCP_CONNECTION_PORT))
        return;

    if (!Requester || (Requester->u1.s1.Type != ALPCP_CLIENT_PORT))
        return;

    Attribute->Ticket = Message->MessageAttributes.WorkOnBehalfTicket;
    if (Attribute->Ticket)
        *Valid |= ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE;
}

NTSTATUS
NTAPI
AlpcpCaptureAttributes(
    _In_ PALPC_PORT Port,
    _In_ BOOLEAN ExistingMessage,
    _In_ ULONG Flags,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPCP_SEND_ATTRIBUTES Captured)
{
    ULONG Allocated, Valid;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(Captured, sizeof(*Captured));
    Captured->PreviousMode = PreviousMode;

    if (!Buffer)
        return STATUS_SUCCESS;

    _SEH2_TRY
    {
        Allocated = AlpcpProbeMessageAttributes(Buffer, FALSE, PreviousMode);
        Valid = *(volatile ULONG *)&Buffer->ValidAttributes;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Valid & ~Allocated)
        return STATUS_INVALID_PARAMETER;

    /* A token attribute is output only and is ignored here */
    Captured->ValidAttributes = Valid;

    if (Valid & ALPC_MESSAGE_SECURITY_ATTRIBUTE)
    {
        Status = AlpcpCaptureSecurityAttribute(Port,
                                               AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_SECURITY_ATTRIBUTE),
                                               PreviousMode,
                                               Captured);
    }

    if (NT_SUCCESS(Status) && (Valid & ALPC_MESSAGE_VIEW_ATTRIBUTE))
    {
        Status = AlpcpCaptureViewAttribute(Port,
                                           AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_VIEW_ATTRIBUTE),
                                           PreviousMode,
                                           Captured);
    }

    if (NT_SUCCESS(Status) && (Valid & ALPC_MESSAGE_CONTEXT_ATTRIBUTE))
    {
        Status = AlpcpCaptureContextAttribute(Port,
                                              AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_CONTEXT_ATTRIBUTE),
                                              Captured);
    }

    if (NT_SUCCESS(Status) && (Valid & ALPC_MESSAGE_HANDLE_ATTRIBUTE))
    {
        Status = AlpcpCaptureHandleAttribute(AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_HANDLE_ATTRIBUTE),
                                             PreviousMode,
                                             Captured);
    }

    if (NT_SUCCESS(Status) && (Valid & ALPC_MESSAGE_DIRECT_ATTRIBUTE))
    {
        Status = AlpcpCaptureDirectAttribute(AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_DIRECT_ATTRIBUTE),
                                             ExistingMessage,
                                             Flags,
                                             Valid,
                                             PreviousMode,
                                             Captured);
    }

    /* No user data is read for a ticket */
    if (NT_SUCCESS(Status) && (Valid & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE))
        Captured->Attributes.WorkOnBehalfTicket = AlpcpCaptureWorkOnBehalfTicket();

    if (!NT_SUCCESS(Status))
        AlpcpReleaseSendAttributes(Captured);

    return Status;
}

/**
 * @brief Whether a view leaving a message also goes away.
 */
static
BOOLEAN
NTAPI
AlpcpViewEndsWithMessage(
    _In_ PKALPC_MESSAGE Message)
{
    /* Only a receiver view made for this message that nobody asked for */
    return Message->u1.s1.ReceiverView && !Message->u1.s1.ViewAttributeRetrieved;
}

/**
 * @brief Give a message the attributes of a send. Caller holds the lock and releases Old afterwards.
 */
VOID
NTAPI
AlpcpInstallAttributes(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured,
    _Out_ PALPCP_SEND_ATTRIBUTES Old)
{
    PKALPC_MESSAGE_ATTRIBUTES Target = &Message->MessageAttributes;
    PKALPC_MESSAGE_ATTRIBUTES Source = &Captured->Attributes;

    RtlZeroMemory(Old, sizeof(*Old));
    Old->Attributes.SecurityData = Target->SecurityData;
    Old->Attributes.View = Target->View;
    Old->Attributes.HandleData = Target->HandleData;
    if (Target->View)
        Old->DeleteView = Captured->UnmapExisting || AlpcpViewEndsWithMessage(Message);

    if (Captured->ContextValid)
    {
        if (Captured->ClientSlot)
            Target->ClientContext = Captured->MessageContext;
        else
            Target->ServerContext = Captured->MessageContext;
    }

    Target->SecurityData = Source->SecurityData;
    Target->View = Source->View;
    Target->HandleData = Source->HandleData;
    Target->WorkOnBehalfTicket = Source->WorkOnBehalfTicket;

    /* A direct event already on the message wins over a new one */
    if (Target->DirectEvent)
    {
        Old->Attributes.DirectEvent = Source->DirectEvent;
        Old->Attributes.DirectEventReferenced = Source->DirectEventReferenced;
    }
    else
    {
        Target->DirectEvent = Source->DirectEvent;
        Target->DirectEventReferenced = Source->DirectEventReferenced;
    }

    Message->u1.s1.ViewAttributeRetrieved = FALSE;
    Message->u1.s1.ReceiverView = (Source->View != NULL) && Captured->ReceiverView;

    Source->SecurityData = NULL;
    Source->View = NULL;
    Source->HandleData = NULL;
    Source->DirectEvent = NULL;
    Source->DirectEventReferenced = FALSE;
}

VOID
NTAPI
AlpcpReleaseSendAttributes(
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured)
{
    PKALPC_MESSAGE_ATTRIBUTES Attributes = &Captured->Attributes;

    if (Attributes->SecurityData)
        AlpcpDereferenceResource(&Attributes->SecurityData->Resource);

    if (Attributes->View)
        AlpcpReleaseMessageView(Attributes->View, Captured->DeleteView);

    if (Attributes->HandleData)
        AlpcpFreeHandleData(Attributes->HandleData);

    if (Attributes->DirectEvent && Attributes->DirectEventReferenced)
        ObDereferenceObject(Attributes->DirectEvent);

    Attributes->SecurityData = NULL;
    Attributes->View = NULL;
    Attributes->HandleData = NULL;
    Attributes->DirectEvent = NULL;
    Attributes->DirectEventReferenced = FALSE;
}

/**
 * @brief Drop what a message still carries. Called without the lock when the message is freed.
 */
VOID
NTAPI
AlpcpReleaseMessageAttributes(
    _Inout_ PKALPC_MESSAGE Message)
{
    ALPCP_SEND_ATTRIBUTES Old;

    AlpcpDetachMessageAttributes(Message, &Old);
    AlpcpReleaseSendAttributes(&Old);
}

/**
 * @brief Take the releasable attributes off a message. The caller releases Old without the lock.
 */
VOID
NTAPI
AlpcpDetachMessageAttributes(
    _Inout_ PKALPC_MESSAGE Message,
    _Out_ PALPCP_SEND_ATTRIBUTES Old)
{
    RtlZeroMemory(Old, sizeof(*Old));
    Old->Attributes = Message->MessageAttributes;
    if (Old->Attributes.View)
        Old->DeleteView = AlpcpViewEndsWithMessage(Message);

    Message->MessageAttributes.SecurityData = NULL;
    Message->MessageAttributes.View = NULL;
    Message->MessageAttributes.HandleData = NULL;
    Message->MessageAttributes.DirectEvent = NULL;
    Message->MessageAttributes.DirectEventReferenced = FALSE;
}

/**
 * @brief Write the attributes a receiver allocated. Raises on a bad buffer, like the copy it runs in.
 */
VOID
NTAPI
AlpcpExposeAttributes(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG Allocated,
    _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer)
{
    PKALPC_SECURITY_DATA Security = Message->MessageAttributes.SecurityData;
    PALPC_SECURITY_ATTR SecurityAttribute;
    ULONG Valid = 0;

    if ((Allocated & ALPC_MESSAGE_SECURITY_ATTRIBUTE) && Security)
    {
        SecurityAttribute = AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
        SecurityAttribute->Flags = 0;
        SecurityAttribute->ContextHandle = Security->Resource.Handle;
        Valid |= ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    }

    if (Allocated & ALPC_MESSAGE_VIEW_ATTRIBUTE)
    {
        AlpcpExposeViewAttribute(Port,
                                 Message,
                                 AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_VIEW_ATTRIBUTE),
                                 &Valid);
    }

    if (Allocated & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
    {
        AlpcpExposeContextAttribute(Port,
                                    Message,
                                    AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_CONTEXT_ATTRIBUTE),
                                    &Valid);
    }

    if (Allocated & ALPC_MESSAGE_HANDLE_ATTRIBUTE)
    {
        AlpcpExposeHandleAttribute(Port,
                                   Message,
                                   AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_HANDLE_ATTRIBUTE),
                                   &Valid);
    }

    if (Allocated & ALPC_MESSAGE_TOKEN_ATTRIBUTE)
    {
        AlpcpExposeTokenAttribute(Port,
                                  Message,
                                  AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_TOKEN_ATTRIBUTE),
                                  &Valid);
    }

    if (Allocated & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE)
    {
        AlpcpExposeWorkOnBehalfAttribute(Port,
                                         Message,
                                         AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE),
                                         &Valid);
    }

    /* Direct events are never reported */
    Buffer->ValidAttributes = Valid;
}

/** @brief 32 bit security attribute in a WOW64 completion list. */
typedef struct _ALPCP_SECURITY_ATTR32
{
    ULONG Flags;
    ULONG QoS;
    ULONG ContextHandle;
} ALPCP_SECURITY_ATTR32, *PALPCP_SECURITY_ATTR32;

/** @brief 32 bit context attribute in a WOW64 completion list. */
typedef struct _ALPCP_CONTEXT_ATTR32
{
    ULONG PortContext;
    ULONG MessageContext;
    ULONG Sequence;
    ULONG MessageId;
    ULONG CallbackId;
} ALPCP_CONTEXT_ATTR32, *PALPCP_CONTEXT_ATTR32;

/**
 * @brief Find an attribute in a buffer laid out for a 32 bit receiver.
 */
static
PVOID
NTAPI
AlpcpAttributeAt32(
    _In_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ ULONG Allocated,
    _In_ ULONG Attribute)
{
    ULONG Higher = Allocated & ~((Attribute << 1) - 1);

    return (PUCHAR)Buffer + AlpcpAttributeSize32(Higher);
}

/**
 * @brief Fill the attributes of a message copied into a completion list. Caller holds the lock.
 *
 * The buffer lives in the locked system mapping of the list; AllocatedAttributes is already set.
 */
VOID
NTAPI
AlpcpExposeListAttributes(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _In_ BOOLEAN Wow64,
    _Inout_ PALPC_MESSAGE_ATTRIBUTES Buffer)
{
    PKALPC_SECURITY_DATA Security = Message->MessageAttributes.SecurityData;
    ULONG Allocated = Buffer->AllocatedAttributes;
    PALPCP_SECURITY_ATTR32 Security32;
    PALPCP_CONTEXT_ATTR32 Context32;
    PALPC_SECURITY_ATTR SecurityAttribute;
    ALPC_CONTEXT_ATTR Context;
    ALPC_TOKEN_ATTR Token;
    BOOLEAN ContextValid;
    ULONG Valid = 0;

    if ((Allocated & ALPC_MESSAGE_SECURITY_ATTRIBUTE) && Security)
    {
        if (Wow64)
        {
            Security32 = AlpcpAttributeAt32(Buffer, Allocated, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
            Security32->Flags = 0;
            Security32->ContextHandle = PtrToUlong(Security->Resource.Handle);
        }
        else
        {
            SecurityAttribute = AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
            SecurityAttribute->Flags = 0;
            SecurityAttribute->ContextHandle = Security->Resource.Handle;
        }
        Valid |= ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    }

    if (Allocated & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
    {
        AlpcpFillContextAttribute(Port, Message, &Context, &ContextValid);
        if (Wow64)
        {
            Context32 = AlpcpAttributeAt32(Buffer, Allocated, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
            Context32->PortContext = PtrToUlong(Context.PortContext);
            Context32->MessageContext = PtrToUlong(Context.MessageContext);
            Context32->Sequence = Context.Sequence;
            Context32->MessageId = Context.MessageId;
            Context32->CallbackId = Context.CallbackId;
        }
        else
        {
            *(PALPC_CONTEXT_ATTR)AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_CONTEXT_ATTRIBUTE) = Context;
        }
        if (ContextValid)
            Valid |= ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    }

    /* Token and ticket layouts are the same for both widths */
    if ((Allocated & ALPC_MESSAGE_TOKEN_ATTRIBUTE) &&
        AlpcpQueryTokenAttribute(Port, Message, TRUE, &Token))
    {
        if (Wow64)
            *(PALPC_TOKEN_ATTR)AlpcpAttributeAt32(Buffer, Allocated, ALPC_MESSAGE_TOKEN_ATTRIBUTE) = Token;
        else
            *(PALPC_TOKEN_ATTR)AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_TOKEN_ATTRIBUTE) = Token;
        Valid |= ALPC_MESSAGE_TOKEN_ATTRIBUTE;
    }

    if (Allocated & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE)
    {
        AlpcpExposeWorkOnBehalfAttribute(Port,
                                         Message,
                                         Wow64 ? AlpcpAttributeAt32(Buffer, Allocated, ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE) :
                                                 AlpcpAttributeAt(Buffer, Allocated, ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE),
                                         &Valid);
    }

    Buffer->ValidAttributes = Valid;
}

/* Impersonation */

static
NTSTATUS
NTAPI
AlpcpImpersonateContext(
    _In_ PSECURITY_CLIENT_CONTEXT Context,
    _In_ BOOLEAN LevelSpecified,
    _In_ SECURITY_IMPERSONATION_LEVEL Level)
{
    BOOLEAN EffectiveOnly;

    if (LevelSpecified)
    {
        if (Level > Context->SecurityQos.ImpersonationLevel)
            return STATUS_ACCESS_DENIED;
    }
    else
    {
        Level = Context->SecurityQos.ImpersonationLevel;
    }

    if (Context->DirectlyAccessClientToken)
        EffectiveOnly = Context->DirectAccessEffectiveOnly;
    else
        EffectiveOnly = Context->SecurityQos.EffectiveOnly;

    return PsImpersonateClient(PsGetCurrentThread(), Context->ClientToken, TRUE, EffectiveOnly, Level);
}

/**
 * @brief Impersonate through the port on the other end, the way a message without its own context does.
 */
static
NTSTATUS
NTAPI
AlpcpImpersonateConnectedPort(
    _In_ PALPC_PORT Port,
    _In_opt_ PETHREAD Waiter,
    _In_ BOOLEAN LevelSpecified,
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _In_ BOOLEAN AllowDynamic,
    _In_ BOOLEAN ExtendedCapture)
{
    SECURITY_CLIENT_CONTEXT Temporary;
    PALPC_PORT Connected;
    NTSTATUS Status;

    Connected = AlpcpReferenceConnectedPort(Port);
    if (!Connected)
        return STATUS_ACCESS_DENIED;

    if (!(Connected->PortAttributes.Flags & ALPC_PORFLG_ALLOW_IMPERSONATION))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (!Connected->u1.s1.DynamicSecurity)
    {
        Status = AlpcpImpersonateContext(&Connected->StaticSecurity, LevelSpecified, Level);
    }
    else if (!AllowDynamic || !Waiter)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (LevelSpecified && (Connected->PortAttributes.SecurityQos.ImpersonationLevel < Level))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else
    {
        /* The extended capture takes an anonymous token over a failure */
        if (ExtendedCapture)
        {
            Status = SeCreateClientSecurityEx(Waiter,
                                              &Connected->PortAttributes.SecurityQos,
                                              FALSE,
                                              &Temporary);
        }
        else
        {
            Status = SeCreateClientSecurity(Waiter,
                                            &Connected->PortAttributes.SecurityQos,
                                            FALSE,
                                            &Temporary);
        }

        if (NT_SUCCESS(Status))
        {
            Status = AlpcpImpersonateContext(&Temporary, LevelSpecified, Level);
            SeDeleteClientSecurity(&Temporary);
        }
    }

    ObDereferenceObject(Connected);
    return Status;
}

static
NTSTATUS
NTAPI
AlpcpImpersonateMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _In_ BOOLEAN ExtendedCapture,
    _In_ BOOLEAN LevelSpecified,
    _In_ SECURITY_IMPERSONATION_LEVEL Level)
{
    PKALPC_SECURITY_DATA Security = NULL;
    PKALPC_MESSAGE Message;
    PETHREAD Waiter = NULL;
    PALPC_PORT Queue;
    NTSTATUS Status;

    AlpcpAcquireLock();

    Status = AlpcpLookupMessage(Port, MessageId, CallbackId, &Message);
    if (NT_SUCCESS(Status))
    {
        Queue = Message->PortQueue;

        /* Only a request still waiting for its reply can be impersonated */
        if ((Message->u1.s1.QueueType != ALPCP_QUEUE_PENDING) ||
            (Message->PortMessage.u2.s2.Type & ALPCP_NO_IMPERSONATE))
        {
            Status = STATUS_ACCESS_DENIED;
        }
        else if ((Queue != Port) &&
                 ((Port->u1.s1.Type != ALPCP_SERVER_PORT) ||
                  (Queue != Port->CommunicationInfo->ConnectionPort)))
        {
            Status = STATUS_ACCESS_DENIED;
        }
        else if (Message->MessageAttributes.SecurityData)
        {
            Security = Message->MessageAttributes.SecurityData;
            if (Security->u1.s1.Revoked)
            {
                Security = NULL;
                Status = STATUS_ACCESS_DENIED;
            }
            else
            {
                Security->u1.s1.Impersonated = TRUE;
                InterlockedIncrement(&Security->Resource.ReferenceCount);
            }
        }
        else
        {
            Waiter = Message->WaitingThread;
            if (Waiter)
                ObReferenceObject(Waiter);
        }
    }

    AlpcpReleaseLock();

    if (!NT_SUCCESS(Status))
        return Status;

    if (Security)
    {
        Status = AlpcpImpersonateContext(&Security->DynamicSecurity, LevelSpecified, Level);
        AlpcpDereferenceResource(&Security->Resource);
    }
    else
    {
        Status = AlpcpImpersonateConnectedPort(Port, Waiter, LevelSpecified, Level, TRUE, ExtendedCapture);
    }

    if (Waiter)
        ObDereferenceObject(Waiter);

    return Status;
}

NTSTATUS
NTAPI
NtAlpcImpersonateClientOfPort(
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE Message,
    _In_ PVOID Flags)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ULONG_PTR Options = (ULONG_PTR)Flags;
    SECURITY_IMPERSONATION_LEVEL Level;
    BOOLEAN LevelSpecified, ExtendedCapture;
    ULONG MessageId = 0, CallbackId = 0;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Message)
    {
        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(Message, sizeof(*Message), sizeof(ULONG));
            MessageId = Message->MessageId;
            CallbackId = Message->CallbackId;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        if (!MessageId)
            return STATUS_INVALID_PARAMETER;
    }

    /* Bits 2 and 3 carry the level; anything above them is invalid */
    if ((Options >> 2) > SecurityDelegation)
        return STATUS_INVALID_PARAMETER;

    Level = (SECURITY_IMPERSONATION_LEVEL)(Options >> 2);
    LevelSpecified = ((Options & 2) != 0) || (Level != SecurityAnonymous);
    ExtendedCapture = (Options & 1) != 0;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Message)
        Status = AlpcpImpersonateConnectedPort(Port, NULL, LevelSpecified, Level, FALSE, FALSE);
    else
        Status = AlpcpImpersonateMessage(Port, MessageId, CallbackId, ExtendedCapture, LevelSpecified, Level);

    ObDereferenceObject(Port);
    return Status;
}
