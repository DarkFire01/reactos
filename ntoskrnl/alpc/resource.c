/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC connection handle tables, port sections, views and security contexts
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* Handle table helpers. Callers hold the ALPC lock. */

static
NTSTATUS
NTAPI
AlpcpInsertHandle(
    _Inout_ PALPC_HANDLE_TABLE Table,
    _Inout_ PALPCP_RESOURCE Resource)
{
    PVOID *Grown;
    ULONG Index;

    if (!Table->Handles)
    {
        Table->Handles = ExAllocatePoolZero(PagedPool,
                                            ALPCP_HANDLE_TABLE_INITIAL * sizeof(PVOID),
                                            TAG_ALPC_HANDLES);
        if (!Table->Handles)
            return STATUS_INSUFFICIENT_RESOURCES;

        Table->TotalHandles = ALPCP_HANDLE_TABLE_INITIAL;
    }

    for (Index = 0; Index < Table->TotalHandles; Index++)
    {
        if (!Table->Handles[Index])
            break;
    }

    if (Index == Table->TotalHandles)
    {
        /* Full: double it and use the first new slot */
        if (Table->TotalHandles > (MAXULONG / 2 / sizeof(PVOID)))
            return STATUS_INSUFFICIENT_RESOURCES;

        Grown = ExAllocatePoolZero(PagedPool,
                                   Table->TotalHandles * 2 * sizeof(PVOID),
                                   TAG_ALPC_HANDLES);
        if (!Grown)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(Grown, Table->Handles, Table->TotalHandles * sizeof(PVOID));
        ExFreePoolWithTag(Table->Handles, TAG_ALPC_HANDLES);
        Table->Handles = Grown;
        Table->TotalHandles *= 2;
    }

    Table->Handles[Index] = Resource;
    Resource->HandleTable = Table;
    Resource->Handle = UlongToHandle(Index + ALPCP_HANDLE_BASE);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
AlpcpRemoveHandle(
    _Inout_ PALPCP_RESOURCE Resource)
{
    PALPC_HANDLE_TABLE Table = Resource->HandleTable;
    ULONG Index;

    if (!Table)
        return;

    Index = HandleToUlong(Resource->Handle) - ALPCP_HANDLE_BASE;
    if ((Index < Table->TotalHandles) && (Table->Handles[Index] == Resource))
        Table->Handles[Index] = NULL;

    Resource->HandleTable = NULL;
}

VOID
NTAPI
AlpcpFreeHandleTable(
    _Inout_ PALPC_HANDLE_TABLE Table)
{
    if (Table->Handles)
        ExFreePoolWithTag(Table->Handles, TAG_ALPC_HANDLES);

    Table->Handles = NULL;
    Table->TotalHandles = 0;
}

/* Reference counting */

static
VOID
NTAPI
AlpcpInitializeResource(
    _Out_ PALPCP_RESOURCE Resource,
    _In_ UCHAR Type,
    _In_ LONG References)
{
    InitializeListHead(&Resource->ResourceListEntry);
    Resource->Type = Type;
    Resource->ReferenceCount = References;
}

/**
 * @brief Take a reference unless the resource is already on its way out.
 */
static
BOOLEAN
NTAPI
AlpcpReferenceResourceSafe(
    _Inout_ PALPCP_RESOURCE Resource)
{
    LONG Count, Seen;

    Count = *(volatile LONG *)&Resource->ReferenceCount;
    while (Count > 0)
    {
        Seen = InterlockedCompareExchange(&Resource->ReferenceCount, Count + 1, Count);
        if (Seen == Count)
            return TRUE;

        Count = Seen;
    }

    return FALSE;
}

/**
 * @brief Drop a region reference. Returns the section the caller dereferences once the lock is gone.
 */
static
PKALPC_SECTION
NTAPI
AlpcpReleaseRegionLocked(
    _Inout_ PKALPC_REGION Region)
{
    PKALPC_SECTION Section;

    Region->ReferenceCount -= 1;
    if (Region->ReferenceCount)
        return NULL;

    Section = Region->Section;
    RemoveEntryList(&Region->RegionListEntry);
    Section->NumberOfRegions -= 1;
    ExFreePoolWithTag(Region, TAG_ALPC_REGION);
    return Section;
}

/**
 * @brief Take a view off its region. Caller holds the lock.
 */
static
PKALPC_SECTION
NTAPI
AlpcpUnlinkView(
    _Inout_ PKALPC_VIEW View)
{
    PKALPC_REGION Region = View->Region;

    if (!Region)
        return NULL;

    RemoveEntryList(&View->ViewListEntry);
    Region->NumberOfViews -= 1;

    if (Region->ReadOnlyView == View)
        Region->ReadOnlyView = NULL;

    if (Region->ReadWriteView == View)
    {
        Region->ReadWriteView = NULL;
        if (Region->ReadOnlyView)
        {
            Region->ReadOnlyView->u1.s1.WriteAccess = TRUE;
            Region->ReadOnlyView = NULL;
        }
    }

    if (!Region->NumberOfViews)
        Region->u1.s1.Secure = FALSE;

    View->Region = NULL;
    return AlpcpReleaseRegionLocked(Region);
}

static
VOID
NTAPI
AlpcpUnmapView(
    _Inout_ PKALPC_VIEW View)
{
    if (View->u1.s1.SystemSpace)
        MmUnmapViewInSystemSpace(View->Address);
    else
        MmUnmapViewOfSection(View->OwnerProcess, View->Address);
}

static
VOID
NTAPI
AlpcpDestroyResource(
    _Inout_ PALPCP_RESOURCE Resource)
{
    PKALPC_SECTION Section = NULL, Owner;
    PKALPC_SECURITY_DATA Security;
    PKALPC_MESSAGE Parked = NULL;
    PKALPC_RESERVE Reserve;
    PKALPC_VIEW View;
    BOOLEAN Unmap = FALSE;

    AlpcpAcquireLock();

    AlpcpRemoveHandle(Resource);
    RemoveEntryList(&Resource->ResourceListEntry);
    InitializeListHead(&Resource->ResourceListEntry);

    if (Resource->Type == ALPCP_RESOURCE_VIEW)
    {
        View = (PKALPC_VIEW)Resource;
        Section = AlpcpUnlinkView(View);
        if (View->Address && !View->u1.s1.Unmapped)
        {
            View->u1.s1.Unmapped = TRUE;
            Unmap = TRUE;
        }
    }
    else if (Resource->Type == ALPCP_RESOURCE_RESERVE)
    {
        /* A message in flight is freed when it is done; a parked one goes now */
        Reserve = (PKALPC_RESERVE)Resource;
        if (Reserve->Message)
        {
            Reserve->Message->Reserve = NULL;
            if (!Reserve->Active)
                Parked = Reserve->Message;
            Reserve->Message = NULL;
        }
    }

    AlpcpReleaseLock();

    if (Parked)
    {
        ExDestroyHandle(AlpcpMessageTable,
                        UlongToHandle(Parked->PortMessage.MessageId & ~ALPCP_RESERVE_ID_FLAG),
                        NULL);
        ExFreePoolWithTag(Parked, TAG_ALPC_MESSAGE);
    }

    switch (Resource->Type)
    {
        case ALPCP_RESOURCE_SECTION:
            Owner = (PKALPC_SECTION)Resource;
            if (Owner->SectionObject)
                ObDereferenceObject(Owner->SectionObject);
            if (Owner->OwnerProcess)
                ObDereferenceObject(Owner->OwnerProcess);
            break;

        case ALPCP_RESOURCE_VIEW:
            View = (PKALPC_VIEW)Resource;
            if (Unmap)
                AlpcpUnmapView(View);
            if (View->OwnerProcess)
                ObDereferenceObject(View->OwnerProcess);
            break;

        case ALPCP_RESOURCE_SECURITY:
            Security = (PKALPC_SECURITY_DATA)Resource;
            if (Security->DynamicSecurity.ClientToken)
            {
                SeDeleteClientSecurity(&Security->DynamicSecurity);
            }
            if (Security->OwningProcess)
                ObDereferenceObject(Security->OwningProcess);
            break;
    }

    if (Resource->OwnerPort)
        ObDereferenceObject(Resource->OwnerPort);

    if (Section)
        AlpcpDereferenceResource(&Section->Resource);

    ExFreePool(Resource);
}

/**
 * @brief Drop a resource reference. Never called with the ALPC lock held.
 */
VOID
NTAPI
AlpcpDereferenceResource(
    _In_ PALPCP_RESOURCE Resource)
{
    LONG Count;

    Count = InterlockedDecrement(&Resource->ReferenceCount);
    ASSERT(Count >= 0);

    if (!Count)
        AlpcpDestroyResource(Resource);
}

/**
 * @brief Mark a resource deleted once. The caller then drops the reference its handle or existence held.
 */
BOOLEAN
NTAPI
AlpcpDeleteResource(
    _Inout_ PALPCP_RESOURCE Resource)
{
    AlpcpAcquireLock();

    if (Resource->Deleted)
    {
        AlpcpReleaseLock();
        return FALSE;
    }

    Resource->Deleted = TRUE;

    /* A view stays mapped until the last message holding it lets go */
    if ((Resource->Type == ALPCP_RESOURCE_SECTION) ||
        (Resource->Type == ALPCP_RESOURCE_RESERVE))
    {
        AlpcpRemoveHandle(Resource);
        RemoveEntryList(&Resource->ResourceListEntry);
        InitializeListHead(&Resource->ResourceListEntry);
    }

    AlpcpReleaseLock();
    return TRUE;
}

static
VOID
NTAPI
AlpcpDeleteView(
    _Inout_ PKALPC_VIEW View)
{
    if (AlpcpDeleteResource(&View->Resource))
        AlpcpDereferenceResource(&View->Resource);
}

PALPCP_RESOURCE
NTAPI
AlpcpLookupResource(
    _In_ PALPC_PORT Port,
    _In_ ALPC_HANDLE Handle,
    _In_ UCHAR Type)
{
    PALPC_HANDLE_TABLE Table;
    PALPCP_RESOURCE Resource = NULL;
    ULONG Index;

    /* Handle values are truncated to 32 bits, so huge values wrap to a bad index */
    Index = (ULONG)(ULONG_PTR)Handle - ALPCP_HANDLE_BASE;

    AlpcpAcquireLock();

    if (Port->CommunicationInfo)
    {
        Table = &Port->CommunicationInfo->HandleTable;
        if (Index < Table->TotalHandles)
            Resource = Table->Handles[Index];

        if (Resource &&
            ((Resource->Type != Type) || !AlpcpReferenceResourceSafe(Resource)))
        {
            Resource = NULL;
        }
    }

    AlpcpReleaseLock();
    return Resource;
}

/**
 * @brief Hand a new resource to a port: table slot, owner reference and resource list.
 */
static
NTSTATUS
NTAPI
AlpcpInsertResourcePort(
    _Inout_ PALPC_PORT Port,
    _Inout_ PALPCP_RESOURCE Resource,
    _In_ BOOLEAN InsertHandle,
    _In_ NTSTATUS DisconnectedStatus)
{
    NTSTATUS Status = STATUS_SUCCESS;

    AlpcpAcquireLock();

    if (Port->u1.s1.Disconnected)
    {
        Status = DisconnectedStatus;
    }
    else if (InsertHandle &&
             (!Port->CommunicationInfo ||
              !NT_SUCCESS(AlpcpInsertHandle(&Port->CommunicationInfo->HandleTable, Resource))))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        if (InsertHandle)
            InterlockedIncrement(&Resource->ReferenceCount);

        ObReferenceObject(Port);
        Resource->OwnerPort = Port;
        InsertTailList(&Port->ResourceListHead, &Resource->ResourceListEntry);
    }

    AlpcpReleaseLock();
    return Status;
}

VOID
NTAPI
AlpcpFlushResourcesPort(
    _Inout_ PALPC_PORT Port)
{
    PALPCP_RESOURCE Resource;
    PLIST_ENTRY Entry;

    AlpcpAcquireLock();

    while (!IsListEmpty(&Port->ResourceListHead))
    {
        Entry = RemoveHeadList(&Port->ResourceListHead);
        InitializeListHead(Entry);
        Resource = CONTAINING_RECORD(Entry, ALPCP_RESOURCE, ResourceListEntry);

        if (!AlpcpReferenceResourceSafe(Resource))
            continue;

        AlpcpReleaseLock();

        if (AlpcpDeleteResource(Resource))
            AlpcpDereferenceResource(Resource);
        AlpcpDereferenceResource(Resource);

        AlpcpAcquireLock();
    }

    AlpcpReleaseLock();
}

/* Reserves */

/**
 * @brief Find a reserve by its id without the high bit. Caller holds the lock; no reference is taken.
 */
PKALPC_RESERVE
NTAPI
AlpcpLookupReserveLocked(
    _In_ PALPC_PORT Port,
    _In_ ULONG ReserveId)
{
    PALPC_HANDLE_TABLE Table;
    PALPCP_RESOURCE Resource;
    ULONG Index = ReserveId - ALPCP_HANDLE_BASE;

    if (!Port->CommunicationInfo)
        return NULL;

    Table = &Port->CommunicationInfo->HandleTable;
    if (Index >= Table->TotalHandles)
        return NULL;

    Resource = Table->Handles[Index];
    if (!Resource ||
        (Resource->Type != ALPCP_RESOURCE_RESERVE) ||
        (Resource->ReferenceCount <= 0))
    {
        return NULL;
    }

    return (PKALPC_RESERVE)Resource;
}

/**
 * @brief Put a finished reserve message back into its reserve.
 * @return FALSE when the reserve is gone and the caller frees the message.
 */
BOOLEAN
NTAPI
AlpcpParkReserveMessage(
    _Inout_ PKALPC_MESSAGE Message)
{
    PKALPC_RESERVE Reserve;
    ULONG MessageId = Message->PortMessage.MessageId | ALPCP_RESERVE_ID_FLAG;

    AlpcpAcquireLock();

    Reserve = Message->Reserve;
    if (Reserve)
    {
        RtlZeroMemory(Message, sizeof(*Message));
        InitializeListHead(&Message->Entry);
        InitializeListHead(&Message->CancelListEntry);
        Message->u1.s1.ReserveMessage = TRUE;
        Message->Reserve = Reserve;
        Message->PortMessage.MessageId = MessageId;
        Message->PortMessage.u1.s1.TotalLength = ALPCP_HEADER_LENGTH;
        Reserve->Active = 0;
    }

    AlpcpReleaseLock();
    return (Reserve != NULL);
}

NTSTATUS
NTAPI
NtAlpcCreateResourceReserve(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ SIZE_T MessageSize,
    _Out_ PALPC_HANDLE ResourceId)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PKALPC_RESERVE Reserve;
    PKALPC_MESSAGE Message;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    /* Only the low 32 bits of the id are ever written */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(ResourceId, sizeof(ULONG), 1);
            *(volatile ULONG *)ResourceId = *(volatile ULONG *)ResourceId;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (MessageSize > ALPCP_RESERVE_MAX_SIZE)
    {
        Status = STATUS_BUFFER_OVERFLOW;
        goto Done;
    }

    if (MessageSize < sizeof(PORT_MESSAGE))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    Reserve = ExAllocatePoolZero(PagedPool, sizeof(*Reserve), TAG_ALPC_RESERVE);
    if (!Reserve)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    AlpcpInitializeResource(&Reserve->Resource, ALPCP_RESOURCE_RESERVE, 1);

    Status = AlpcpAllocateMessage(&Message);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Reserve, TAG_ALPC_RESERVE);
        goto Done;
    }

    /* The message waits in the reserve with the high bit set until a send takes it */
    Message->u1.s1.ReserveMessage = TRUE;
    Message->Reserve = Reserve;
    Message->PortMessage.MessageId |= ALPCP_RESERVE_ID_FLAG;
    Reserve->Message = Message;
    Reserve->Size = MessageSize;

    Status = AlpcpInsertResourcePort(Port, &Reserve->Resource, TRUE, STATUS_PORT_DISCONNECTED);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            *(PULONG)ResourceId = HandleToUlong(Reserve->Resource.Handle) | ALPCP_RESERVE_ID_FLAG;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* The handle table keeps it; on failure this frees the reserve and its message */
    AlpcpDereferenceResource(&Reserve->Resource);

Done:
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS
NTAPI
NtAlpcDeleteResourceReserve(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ ALPC_HANDLE ResourceId)
{
    PALPCP_RESOURCE Reserve;
    PALPC_PORT Port;
    ULONG Id = (ULONG)(ULONG_PTR)ResourceId;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags || !(Id & ALPCP_RESERVE_ID_FLAG))
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Reserve = AlpcpLookupResource(Port,
                                  UlongToHandle(Id & ~ALPCP_RESERVE_ID_FLAG),
                                  ALPCP_RESOURCE_RESERVE);
    if (!Reserve)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else
    {
        if (AlpcpDeleteResource(Reserve))
            AlpcpDereferenceResource(Reserve);
        else
            Status = STATUS_DELETE_PENDING;

        AlpcpDereferenceResource(Reserve);
    }

    ObDereferenceObject(Port);
    return Status;
}

/* Sections */

static
NTSTATUS
NTAPI
AlpcpCreateSection(
    _In_ PALPC_PORT Port,
    _In_ BOOLEAN Secure,
    _In_opt_ HANDLE SectionHandle,
    _In_ SIZE_T SectionSize,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PKALPC_SECTION *Section)
{
    PKALPC_SECTION NewSection;
    LARGE_INTEGER MaximumSize;
    PVOID SectionObject = NULL;
    SIZE_T Size;
    NTSTATUS Status;

    if (!SectionSize || (SectionHandle && Secure))
        return STATUS_INVALID_PARAMETER;

    if (Port->PortAttributes.Flags & ALPC_PORFLG_DIRECT_MESSAGE)
        return STATUS_LPC_INVALID_CONNECTION_USAGE;

    Size = ROUND_UP(SectionSize, MM_ALLOCATION_GRANULARITY);
    if (Size < SectionSize)
        return STATUS_INVALID_PARAMETER;

    NewSection = ExAllocatePoolZero(PagedPool, sizeof(*NewSection), TAG_ALPC_SECTION);
    if (!NewSection)
        return STATUS_INSUFFICIENT_RESOURCES;

    AlpcpInitializeResource(&NewSection->Resource, ALPCP_RESOURCE_SECTION, 1);
    InitializeListHead(&NewSection->RegionListHead);
    NewSection->Size = Size;
    NewSection->OwnerProcess = PsGetCurrentProcess();
    ObReferenceObject(NewSection->OwnerProcess);

    if (SectionHandle)
    {
        Status = ObReferenceObjectByHandle(SectionHandle,
                                           SECTION_MAP_READ | SECTION_MAP_WRITE,
                                           MmSectionObjectType,
                                           PreviousMode,
                                           &SectionObject,
                                           NULL);
    }
    else
    {
        NewSection->u1.s1.Internal = TRUE;
        NewSection->u1.s1.Secure = Secure;
        MaximumSize.QuadPart = Size;
        Status = MmCreateSection(&SectionObject,
                                 SECTION_ALL_ACCESS,
                                 NULL,
                                 &MaximumSize,
                                 PAGE_READWRITE,
                                 SEC_COMMIT,
                                 NULL,
                                 NULL);
    }

    if (NT_SUCCESS(Status))
    {
        NewSection->SectionObject = SectionObject;
        Status = AlpcpInsertResourcePort(Port, &NewSection->Resource, TRUE, STATUS_PORT_DISCONNECTED);
    }

    if (!NT_SUCCESS(Status))
    {
        AlpcpDereferenceResource(&NewSection->Resource);
        return Status;
    }

    *Section = NewSection;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtAlpcCreatePortSection(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_opt_ HANDLE SectionHandle,
    _In_ SIZE_T SectionSize,
    _Out_ PALPC_HANDLE AlpcSectionHandle,
    _Out_ PSIZE_T ActualSectionSize)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PKALPC_SECTION Section;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if ((Flags & ~ALPCP_SECTION_SECURE) ||
        ((Flags & ALPCP_SECTION_SECURE) && SectionHandle))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(AlpcSectionHandle, sizeof(*AlpcSectionHandle), 1);
            ProbeForWrite(ActualSectionSize, sizeof(*ActualSectionSize), 1);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = AlpcpCreateSection(Port,
                                (Flags & ALPCP_SECTION_SECURE) != 0,
                                SectionHandle,
                                SectionSize,
                                PreviousMode,
                                &Section);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            *AlpcSectionHandle = Section->Resource.Handle;
            *ActualSectionSize = Section->Size;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        /* The handle table keeps it */
        AlpcpDereferenceResource(&Section->Resource);
    }

    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS
NTAPI
NtAlpcDeletePortSection(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ ALPC_HANDLE SectionHandle)
{
    PALPCP_RESOURCE Section;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Section = AlpcpLookupResource(Port, SectionHandle, ALPCP_RESOURCE_SECTION);
    if (!Section)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else
    {
        if (AlpcpDeleteResource(Section))
            AlpcpDereferenceResource(Section);
        else
            Status = STATUS_DELETE_PENDING;

        AlpcpDereferenceResource(Section);
    }

    ObDereferenceObject(Port);
    return Status;
}

/* Regions and views */

static
NTSTATUS
NTAPI
AlpcpCreateRegion(
    _Inout_ PKALPC_SECTION Section,
    _In_ SIZE_T Size,
    _Out_ PKALPC_REGION *Region)
{
    PKALPC_REGION NewRegion, Current, Best = NULL;
    PLIST_ENTRY Entry, InsertBefore = NULL;
    SIZE_T ViewSize, RegionSize, End = 0, Gap, BestGap = 0, BestOffset = 0;

    if (Section->OwnerProcess != PsGetCurrentProcess())
        return STATUS_ACCESS_DENIED;

    ViewSize = ROUND_TO_PAGES(Size);
    RegionSize = ROUND_UP(Size, MM_ALLOCATION_GRANULARITY);
    if ((ViewSize < Size) || (RegionSize < Size))
        return STATUS_INVALID_PARAMETER;

    NewRegion = ExAllocatePoolZero(PagedPool, sizeof(*NewRegion), TAG_ALPC_REGION);
    if (!NewRegion)
        return STATUS_INSUFFICIENT_RESOURCES;

    InitializeListHead(&NewRegion->ViewListHead);
    NewRegion->Size = RegionSize;
    NewRegion->ViewSize = ViewSize;
    NewRegion->ReferenceCount = 1;

    AlpcpAcquireLock();

    /* Regions are kept sorted by offset; take an exact gap, else the smallest one that fits */
    for (Entry = Section->RegionListHead.Flink; Entry != &Section->RegionListHead; Entry = Entry->Flink)
    {
        Current = CONTAINING_RECORD(Entry, KALPC_REGION, RegionListEntry);
        Gap = Current->Offset - End;

        if (Gap == RegionSize)
        {
            InsertBefore = Entry;
            NewRegion->Offset = End;
            break;
        }

        if ((Gap > RegionSize) && (!Best || (Gap < BestGap)))
        {
            Best = Current;
            BestGap = Gap;
            BestOffset = End;
        }

        End = Current->Offset + Current->Size;
    }

    if (!InsertBefore)
    {
        if (Best)
        {
            InsertBefore = &Best->RegionListEntry;
            NewRegion->Offset = BestOffset;
        }
        else if ((Section->Size >= End) && (Section->Size - End >= RegionSize))
        {
            InsertBefore = &Section->RegionListHead;
            NewRegion->Offset = End;
        }
    }

    if (!InsertBefore)
    {
        AlpcpReleaseLock();
        ExFreePoolWithTag(NewRegion, TAG_ALPC_REGION);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    InsertTailList(InsertBefore, &NewRegion->RegionListEntry);
    NewRegion->Section = Section;
    Section->NumberOfRegions += 1;
    InterlockedIncrement(&Section->Resource.ReferenceCount);

    AlpcpReleaseLock();

    *Region = NewRegion;
    return STATUS_SUCCESS;
}

/**
 * @brief Map a region for a port. The new view carries an existence reference and one for the caller.
 */
static
NTSTATUS
NTAPI
AlpcpCreateView(
    _Inout_ PKALPC_REGION Region,
    _Inout_ PALPC_PORT Port,
    _In_ BOOLEAN ForDelivery,
    _Out_ PKALPC_VIEW *View)
{
    PKALPC_SECTION Section = Region->Section;
    PKALPC_VIEW NewView;
    LARGE_INTEGER Offset;
    SIZE_T ViewSize;
    PVOID Base = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    AlpcpAcquireLock();

    if (Port->u1.s1.Disconnected)
    {
        Status = STATUS_PORT_DISCONNECTED;
    }
    else if (Port->PortAttributes.MaxViewSize &&
             (Port->PortAttributes.MaxViewSize < Region->ViewSize))
    {
        Status = STATUS_QUOTA_EXCEEDED;
    }
    else if (!ForDelivery && Region->u1.s1.Secure &&
             ((Region->NumberOfViews >= 2) || Region->ReadWriteView))
    {
        Status = STATUS_ACCESS_DENIED;
    }

    AlpcpReleaseLock();

    if (!NT_SUCCESS(Status))
        return Status;

    NewView = ExAllocatePoolZero(PagedPool, sizeof(*NewView), TAG_ALPC_VIEW);
    if (!NewView)
        return STATUS_INSUFFICIENT_RESOURCES;

    AlpcpInitializeResource(&NewView->Resource, ALPCP_RESOURCE_VIEW, 2);
    InitializeListHead(&NewView->ViewListEntry);

    Offset.QuadPart = Region->Offset;
    ViewSize = Region->ViewSize;

    if (Port->PortAttributes.Flags & ALPC_PORFLG_SYSTEM_PROCESS)
    {
        Status = MmMapViewInSystemSpaceEx(Section->SectionObject, &Base, &ViewSize, &Offset, 0);
        NewView->u1.s1.SystemSpace = TRUE;
    }
    else
    {
        Status = MmMapViewOfSection(Section->SectionObject,
                                    Port->OwnerProcess,
                                    &Base,
                                    0,
                                    0,
                                    &Offset,
                                    &ViewSize,
                                    ViewUnmap,
                                    0,
                                    PAGE_READWRITE);
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(NewView, TAG_ALPC_VIEW);
        return Status;
    }

    NewView->Address = Base;
    NewView->Size = ViewSize;
    NewView->u1.s1.WriteAccess = TRUE;
    NewView->OwnerProcess = Port->OwnerProcess;
    ObReferenceObject(NewView->OwnerProcess);

    AlpcpAcquireLock();

    if (Port->u1.s1.Disconnected)
    {
        Status = STATUS_PORT_DISCONNECTED;
    }
    else
    {
        Region->ReferenceCount += 1;
        NewView->Region = Region;
        InsertTailList(&Region->ViewListHead, &NewView->ViewListEntry);
        Region->NumberOfViews += 1;

        if (!ForDelivery && Region->u1.s1.Secure)
            Region->ReadWriteView = NewView;

        ObReferenceObject(Port);
        NewView->Resource.OwnerPort = Port;
        InsertTailList(&Port->ResourceListHead, &NewView->Resource.ResourceListEntry);
    }

    AlpcpReleaseLock();

    if (!NT_SUCCESS(Status))
    {
        AlpcpUnmapView(NewView);
        ObDereferenceObject(NewView->OwnerProcess);
        ExFreePoolWithTag(NewView, TAG_ALPC_VIEW);
        return Status;
    }

    *View = NewView;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
AlpcpReleaseRegion(
    _Inout_ PKALPC_REGION Region)
{
    PKALPC_SECTION Section;

    AlpcpAcquireLock();
    Section = AlpcpReleaseRegionLocked(Region);
    AlpcpReleaseLock();

    if (Section)
        AlpcpDereferenceResource(&Section->Resource);
}

NTSTATUS
NTAPI
NtAlpcCreateSectionView(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _Inout_ PALPC_DATA_VIEW_ATTR ViewAttributes)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ALPC_DATA_VIEW_ATTR Local;
    PALPCP_RESOURCE Section;
    PKALPC_REGION Region;
    PKALPC_VIEW View;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWrite(ViewAttributes, sizeof(*ViewAttributes), sizeof(ULONG));

        Local = *ViewAttributes;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Local.Flags || !Local.ViewSize || Local.ViewBase)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Section = AlpcpLookupResource(Port, Local.SectionHandle, ALPCP_RESOURCE_SECTION);
    if (!Section)
    {
        ObDereferenceObject(Port);
        return STATUS_INVALID_HANDLE;
    }

    Status = AlpcpCreateRegion((PKALPC_SECTION)Section, Local.ViewSize, &Region);
    if (NT_SUCCESS(Status))
    {
        Status = AlpcpCreateView(Region, Port, FALSE, &View);
        AlpcpReleaseRegion(Region);
    }

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            ViewAttributes->ViewBase = View->Address;
            ViewAttributes->ViewSize = View->Size;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
            AlpcpDeleteView(View);

        /* The view keeps its existence reference until it is deleted */
        AlpcpDereferenceResource(&View->Resource);
    }

    AlpcpDereferenceResource(Section);
    ObDereferenceObject(Port);
    return Status;
}

/**
 * @brief Find the view a port owns at an address.
 */
PKALPC_VIEW
NTAPI
AlpcpLocatePortView(
    _In_ PALPC_PORT Port,
    _In_ PVOID ViewBase)
{
    PALPCP_RESOURCE Resource;
    PKALPC_VIEW View;
    PLIST_ENTRY Entry;

    AlpcpAcquireLock();

    for (Entry = Port->ResourceListHead.Flink; Entry != &Port->ResourceListHead; Entry = Entry->Flink)
    {
        Resource = CONTAINING_RECORD(Entry, ALPCP_RESOURCE, ResourceListEntry);
        if (Resource->Type != ALPCP_RESOURCE_VIEW)
            continue;

        View = (PKALPC_VIEW)Resource;
        if ((View->Address == ViewBase) && AlpcpReferenceResourceSafe(Resource))
        {
            AlpcpReleaseLock();
            return View;
        }
    }

    AlpcpReleaseLock();
    return NULL;
}

NTSTATUS
NTAPI
NtAlpcDeleteSectionView(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ PVOID ViewBase)
{
    PKALPC_VIEW View;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    View = AlpcpLocatePortView(Port, ViewBase);
    if (!View)
    {
        Status = STATUS_INVALID_ADDRESS;
    }
    else
    {
        if (AlpcpDeleteResource(&View->Resource))
            AlpcpDereferenceResource(&View->Resource);
        else
            Status = STATUS_DELETE_PENDING;

        AlpcpDereferenceResource(&View->Resource);
    }

    ObDereferenceObject(Port);
    return Status;
}

/**
 * @brief Account a view to one more message and apply the secure delivery rules.
 */
NTSTATUS
NTAPI
AlpcpPrepareViewForDelivery(
    _Inout_ PKALPC_VIEW View,
    _In_ BOOLEAN Secure,
    _In_ BOOLEAN AutoRelease)
{
    PKALPC_REGION Region;
    NTSTATUS Status = STATUS_SUCCESS;

    AlpcpAcquireLock();

    Region = View->Region;
    if (!Region)
    {
        Status = STATUS_INVALID_ADDRESS;
    }
    else if (!Region->u1.s1.Secure)
    {
        /*
         * A lone view becomes the writable one. With two views the sender's
         * mapping would have to be write protected first, which mm cannot do
         * yet, so delivery goes on without secure mode.
         */
        if (Secure && !View->NumberOfOwnerMessages && (Region->NumberOfViews == 1))
        {
            Region->ReadWriteView = View;
            Region->u1.s1.Secure = TRUE;
        }

        View->NumberOfOwnerMessages += 1;
    }
    else if (View != Region->ReadWriteView)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (!Secure)
    {
        if (Region->ReadOnlyView)
        {
            Region->ReadOnlyView->u1.s1.WriteAccess = TRUE;
            Region->ReadOnlyView = NULL;
        }

        Region->ReadWriteView = NULL;
        Region->u1.s1.Secure = FALSE;
        View->NumberOfOwnerMessages += 1;
    }
    else if (View->NumberOfOwnerMessages)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else
    {
        View->NumberOfOwnerMessages += 1;
    }

    View->u1.s1.AutoRelease = AutoRelease;

    AlpcpReleaseLock();
    return Status;
}

VOID
NTAPI
AlpcpReleaseMessageView(
    _In_ PKALPC_VIEW View,
    _In_ BOOLEAN Delete)
{
    AlpcpAcquireLock();
    if (View->NumberOfOwnerMessages)
        View->NumberOfOwnerMessages -= 1;
    AlpcpReleaseLock();

    if (Delete)
        AlpcpDeleteView(View);

    AlpcpDereferenceResource(&View->Resource);
}

/**
 * @brief Swap the sender's view on a message for one the receiving port owns.
 */
NTSTATUS
NTAPI
AlpcpDeliverView(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message)
{
    PKALPC_VIEW Sender = Message->MessageAttributes.View;
    PKALPC_VIEW Receiver = NULL, Current;
    PKALPC_REGION Region;
    PLIST_ENTRY Entry;
    BOOLEAN AutoRelease;
    NTSTATUS Status;

    AlpcpAcquireLock();

    Region = Sender->Region;
    if (Region)
    {
        for (Entry = Region->ViewListHead.Flink; Entry != &Region->ViewListHead; Entry = Entry->Flink)
        {
            Current = CONTAINING_RECORD(Entry, KALPC_VIEW, ViewListEntry);
            if ((Current->Resource.OwnerPort == Port) &&
                !Current->Resource.Deleted &&
                AlpcpReferenceResourceSafe(&Current->Resource))
            {
                Receiver = Current;
                break;
            }
        }

        if (!Receiver)
            Region->ReferenceCount += 1;
    }

    AlpcpReleaseLock();

    if (!Region)
    {
        Status = STATUS_INVALID_ADDRESS;
    }
    else if (!Receiver)
    {
        Status = AlpcpCreateView(Region, Port, TRUE, &Receiver);
        AlpcpReleaseRegion(Region);
    }
    else
    {
        Status = STATUS_SUCCESS;
    }

    if (!NT_SUCCESS(Status))
    {
        Message->MessageAttributes.View = NULL;
        AlpcpReleaseMessageView(Sender, Sender->u1.s1.AutoRelease);
        return Status;
    }

    AlpcpAcquireLock();

    Receiver->NumberOfOwnerMessages += 1;

    /* Secure mode hands write access over to the receiver */
    if (Region->u1.s1.Secure && (Region->ReadWriteView == Sender) && (Receiver != Sender))
    {
        Sender->u1.s1.WriteAccess = FALSE;
        Region->ReadOnlyView = Sender;
        Region->ReadWriteView = Receiver;
    }

    if (Sender->NumberOfOwnerMessages)
        Sender->NumberOfOwnerMessages -= 1;

    AutoRelease = Sender->u1.s1.AutoRelease && (Receiver != Sender);
    Message->MessageAttributes.View = Receiver;
    Message->u1.s1.ReceiverView = TRUE;

    AlpcpReleaseLock();

    if (AutoRelease)
        AlpcpDeleteView(Sender);

    AlpcpDereferenceResource(&Sender->Resource);
    return STATUS_SUCCESS;
}

/* Security contexts */

NTSTATUS
NTAPI
AlpcpCreateSecurityContext(
    _In_ PALPC_PORT Port,
    _In_ PETHREAD Thread,
    _In_ BOOLEAN InsertHandle,
    _In_ PSECURITY_QUALITY_OF_SERVICE Qos,
    _Out_ PKALPC_SECURITY_DATA *Context)
{
    PKALPC_SECURITY_DATA NewContext;
    NTSTATUS Status;

    NewContext = ExAllocatePoolZero(PagedPool, sizeof(*NewContext), TAG_ALPC_SECURITY);
    if (!NewContext)
        return STATUS_INSUFFICIENT_RESOURCES;

    AlpcpInitializeResource(&NewContext->Resource, ALPCP_RESOURCE_SECURITY, 1);
    NewContext->Resource.Handle = ALPCP_SECURITY_NO_HANDLE;

    Status = SeCreateClientSecurity(Thread, Qos, FALSE, &NewContext->DynamicSecurity);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(NewContext, TAG_ALPC_SECURITY);
        return Status;
    }

    NewContext->OwningProcess = PsGetThreadProcess(Thread);
    ObReferenceObject(NewContext->OwningProcess);

    if (InsertHandle)
    {
        /* A disconnected port reports a resource failure here, not a disconnect */
        Status = AlpcpInsertResourcePort(Port,
                                         &NewContext->Resource,
                                         TRUE,
                                         STATUS_INSUFFICIENT_RESOURCES);
        if (!NT_SUCCESS(Status))
        {
            AlpcpDereferenceResource(&NewContext->Resource);
            return Status;
        }
    }

    *Context = NewContext;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtAlpcCreateSecurityContext(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _Inout_ PALPC_SECURITY_ATTR SecurityAttribute)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    SECURITY_QUALITY_OF_SERVICE Qos;
    PSECURITY_QUALITY_OF_SERVICE UserQos;
    PKALPC_SECURITY_DATA Context;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWrite(SecurityAttribute, sizeof(*SecurityAttribute), sizeof(PVOID));

        UserQos = SecurityAttribute->QoS;
        if (UserQos)
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(UserQos, sizeof(*UserQos), sizeof(ULONG));
            Qos = *UserQos;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       PreviousMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!UserQos)
        Qos = Port->PortAttributes.SecurityQos;

    Status = AlpcpCreateSecurityContext(Port, PsGetCurrentThread(), TRUE, &Qos, &Context);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            SecurityAttribute->ContextHandle = Context->Resource.Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        AlpcpDereferenceResource(&Context->Resource);
    }

    ObDereferenceObject(Port);
    return Status;
}

/**
 * @brief Kernel export: create a security context for any thread, with a kernel port handle.
 */
NTSTATUS
NTAPI
AlpcCreateSecurityContext(
    _In_ HANDLE PortHandle,
    _In_ PETHREAD Thread,
    _Reserved_ ULONG Flags,
    _Inout_ PALPC_SECURITY_ATTR SecurityAttribute)
{
    PSECURITY_QUALITY_OF_SERVICE Qos;
    PKALPC_SECURITY_DATA Context;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       KernelMode,
                                       (PVOID*)&Port,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Qos = SecurityAttribute->QoS;
    if (!Qos)
        Qos = &Port->PortAttributes.SecurityQos;

    Status = AlpcpCreateSecurityContext(Port, Thread, TRUE, Qos, &Context);
    if (NT_SUCCESS(Status))
    {
        SecurityAttribute->ContextHandle = Context->Resource.Handle;
        AlpcpDereferenceResource(&Context->Resource);
    }

    ObDereferenceObject(Port);
    return Status;
}

/**
 * @brief Common front of the delete and revoke calls: flags, port and owner checks.
 */
static
NTSTATUS
NTAPI
AlpcpReferenceOwnSecurityContext(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ ALPC_HANDLE ContextHandle,
    _Out_ PALPC_PORT *Port,
    _Out_ PKALPC_SECURITY_DATA *Context)
{
    PALPCP_RESOURCE Resource;
    PALPC_PORT OwnerPort;
    NTSTATUS Status;

    if (Flags)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(PortHandle,
                                       PORT_CONNECT,
                                       AlpcPortObjectType,
                                       ExGetPreviousMode(),
                                       (PVOID*)&OwnerPort,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Resource = AlpcpLookupResource(OwnerPort, ContextHandle, ALPCP_RESOURCE_SECURITY);
    if (!Resource)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (Resource->OwnerPort != OwnerPort)
    {
        /* The table is shared with the peer; only the creating port may change it */
        AlpcpDereferenceResource(Resource);
        Status = STATUS_ACCESS_DENIED;
    }

    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(OwnerPort);
        return Status;
    }

    *Port = OwnerPort;
    *Context = (PKALPC_SECURITY_DATA)Resource;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtAlpcDeleteSecurityContext(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ ALPC_HANDLE ContextHandle)
{
    PKALPC_SECURITY_DATA Context;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    Status = AlpcpReferenceOwnSecurityContext(PortHandle, Flags, ContextHandle, &Port, &Context);
    if (!NT_SUCCESS(Status))
        return Status;

    if (AlpcpDeleteResource(&Context->Resource))
        AlpcpDereferenceResource(&Context->Resource);
    else
        Status = STATUS_DELETE_PENDING;

    AlpcpDereferenceResource(&Context->Resource);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS
NTAPI
NtAlpcRevokeSecurityContext(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ ALPC_HANDLE ContextHandle)
{
    PKALPC_SECURITY_DATA Context;
    PALPC_PORT Port;
    NTSTATUS Status;

    PAGED_CODE();

    Status = AlpcpReferenceOwnSecurityContext(PortHandle, Flags, ContextHandle, &Port, &Context);
    if (!NT_SUCCESS(Status))
        return Status;

    AlpcpAcquireLock();
    if (Context->u1.s1.Impersonated)
        Status = STATUS_UNSUCCESSFUL;
    else
        Context->u1.s1.Revoked = TRUE;
    AlpcpReleaseLock();

    AlpcpDereferenceResource(&Context->Resource);
    ObDereferenceObject(Port);
    return Status;
}
