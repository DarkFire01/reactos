/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel Streaming
 * FILE:            drivers/wdm/audio/backpln/portcls/api.cpp
 * PURPOSE:         Port api functions
 * PROGRAMMER:      Johannes Anderwald
 */

#include "private.hpp"

#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
KsoDispatchCreateWithGenericFactory(
    LONG Unknown,
    PIRP Irp)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

IIrpTarget *
NTAPI
KsoGetIrpTargetFromFileObject(
    PFILE_OBJECT FileObject)
{
    PC_ASSERT(FileObject);

    // IrpTarget is stored in FsContext
    return (IIrpTarget*)FileObject->FsContext;
}

IIrpTarget *
NTAPI
KsoGetIrpTargetFromIrp(
    PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;

    // get current irp stack location
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    // IIrpTarget is stored in Context member
    return (IIrpTarget*)IoStack->FileObject->FsContext;
}

/* Copies the KSEVENT a request starts with, and the node or pin id that may follow it */
static
NTSTATUS
PcReadEventRequest(
    _In_ PIRP Irp,
    _Out_ PKSE_NODE Input,
    _Out_ PULONG InputLength)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Length = IoStack->Parameters.DeviceIoControl.InputBufferLength;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(Input, sizeof(*Input));
    *InputLength = Length;
    if (Length < sizeof(KSEVENT))
        return STATUS_INVALID_BUFFER_SIZE;

    _SEH2_TRY
    {
        if (Irp->RequestorMode == UserMode)
            ProbeForRead(IoStack->Parameters.DeviceIoControl.Type3InputBuffer, Length, 1);
        RtlCopyMemory(Input, IoStack->Parameters.DeviceIoControl.Type3InputBuffer, min(Length, sizeof(*Input)));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Status;
}

/* The automation table an event request goes to: a node, the pin or the filter */
static
const PCAUTOMATION_TABLE *
PcEventAutomationTable(
    _In_ PSUBDEVICE_DESCRIPTOR Descriptor,
    _In_ BOOL Topology,
    _In_ ULONG NodeId)
{
    PPCFILTER_DESCRIPTOR Filter = Descriptor->DeviceDescriptor;

    if (!Filter)
        return NULL;

    if (Topology)
    {
        if (NodeId >= Filter->NodeCount || !Filter->Nodes)
            return NULL;
        return ((const PCNODE_DESCRIPTOR *)((ULONG_PTR)Filter->Nodes + NodeId * Filter->NodeSize))->AutomationTable;
    }

    if (Descriptor->UnknownStream)
    {
        if (Descriptor->PinId >= Filter->PinCount || !Filter->Pins)
            return NULL;
        return ((const PCPIN_DESCRIPTOR *)((ULONG_PTR)Filter->Pins + Descriptor->PinId * Filter->PinSize))->AutomationTable;
    }
    return Filter->AutomationTable;
}

static
const PCEVENT_ITEM *
PcFindEventItem(
    _In_opt_ const PCAUTOMATION_TABLE *Table,
    _In_ const GUID *Set,
    _In_ ULONG EventId)
{
    const PCEVENT_ITEM *Item;
    ULONG Index;

    if (!Table || !Table->Events)
        return NULL;

    Item = Table->Events;
    for (Index = 0; Index < Table->EventCount; Index++)
    {
        if (Item->Set && IsEqualGUIDAligned(*Item->Set, *Set) && Item->Id == EventId)
            return Item;
        Item = (const PCEVENT_ITEM *)((ULONG_PTR)Item + Table->EventItemSize);
    }
    return NULL;
}

/* KS calls this when a client enables an automation table event; the miniport adds the entry to its list */
static
NTSTATUS
NTAPI
PcEventItemAdd(
    _In_ PIRP Irp,
    _In_ PKSEVENTDATA EventData,
    _Inout_ PKSEVENT_ENTRY EventEntry)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSEVENT_ITEM_IRP_STORAGE(Irp);
    PPC_EVENT_ENTRY_DATA Data = (PPC_EVENT_ENTRY_DATA)(EventEntry + 1);
    const PCEVENT_ITEM *Item;
    PPCEVENT_REQUEST Request;
    KSE_NODE Input;
    ULONG Length, Target;
    BOOL Topology;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(EventData);

    Status = PcReadEventRequest(Irp, &Input, &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Only a KSE_NODE or KSE_PIN sized request names a node or pin */
    Target = (Length == sizeof(KSE_NODE)) ? Input.NodeId : 0;
    Topology = (Input.Event.Flags & KSEVENT_TYPE_TOPOLOGY) != 0;

    Item = PcFindEventItem(PcEventAutomationTable(Descriptor, Topology, Target),
                           EventEntry->EventSet->Set, EventEntry->EventItem->EventId);
    if (!Item || !Item->Handler)
        return STATUS_NOT_FOUND;

    Request = (PPCEVENT_REQUEST)AllocateItem(NonPagedPool, sizeof(*Request), TAG_PORTCLASS);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    Data->EventItem = Item;
    Data->MajorTarget = Descriptor->UnknownMiniport;
    Data->MinorTarget = Descriptor->UnknownStream;
    Data->PinId = Topology ? Descriptor->PinId : Target;
    Data->NodeId = Topology ? Target : MAXULONG;

    Request->MajorTarget = Data->MajorTarget;
    Request->MinorTarget = Data->MinorTarget;
    Request->Node = Target;
    Request->EventItem = Item;
    Request->EventEntry = EventEntry;
    Request->Verb = PCEVENT_VERB_ADD;
    Request->Irp = Irp;

    Status = Item->Handler(Request);
    if (Status != STATUS_PENDING)
        FreeItem(Request, TAG_PORTCLASS);
    if (!NT_SUCCESS(Status))
        DPRINT1("Miniport refused event %lu node %lu, status %lx\n", Item->Id, Target, Status);
    return Status;
}

/* KS calls this with the list lock held when the event is disabled or its file closes */
static
VOID
NTAPI
PcEventItemRemove(
    _In_ PFILE_OBJECT FileObject,
    _Inout_ PKSEVENT_ENTRY EventEntry)
{
    PPC_EVENT_ENTRY_DATA Data = (PPC_EVENT_ENTRY_DATA)(EventEntry + 1);
    PCEVENT_REQUEST Request;

    UNREFERENCED_PARAMETER(FileObject);

    if (Data->EventItem && Data->EventItem->Handler)
    {
        RtlZeroMemory(&Request, sizeof(Request));
        Request.MajorTarget = Data->MajorTarget;
        Request.MinorTarget = Data->MinorTarget;
        Request.Node = Data->NodeId;
        Request.EventItem = Data->EventItem;
        Request.EventEntry = EventEntry;
        Request.Verb = PCEVENT_VERB_REMOVE;
        Data->EventItem->Handler(&Request);
    }
    RemoveEntryList(&EventEntry->ListEntry);
}

static
NTSTATUS
NTAPI
PcEventItemSupport(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_opt_ PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSEVENT_ITEM_IRP_STORAGE(Irp);
    const PCEVENT_ITEM *Item;
    PPCEVENT_REQUEST EventRequest;
    KSE_NODE Input;
    ULONG Length, Target;
    BOOL Topology;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Data);

    Status = PcReadEventRequest(Irp, &Input, &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    Target = (Length == sizeof(KSE_NODE)) ? Input.NodeId : 0;
    Topology = (Request->Flags & KSEVENT_TYPE_TOPOLOGY) != 0;
    Item = PcFindEventItem(PcEventAutomationTable(Descriptor, Topology, Target), &Request->Set, Request->Id);
    if (!Item || !Item->Handler)
        return STATUS_NOT_FOUND;

    EventRequest = (PPCEVENT_REQUEST)AllocateItem(NonPagedPool, sizeof(*EventRequest), TAG_PORTCLASS);
    if (!EventRequest)
        return STATUS_INSUFFICIENT_RESOURCES;

    EventRequest->MajorTarget = Descriptor->UnknownMiniport;
    EventRequest->MinorTarget = Descriptor->UnknownStream;
    EventRequest->Node = Target;
    EventRequest->EventItem = Item;
    EventRequest->Verb = PCEVENT_VERB_SUPPORT;
    EventRequest->Irp = Irp;

    Status = Item->Handler(EventRequest);
    if (Status != STATUS_PENDING)
        FreeItem(EventRequest, TAG_PORTCLASS);
    return Status;
}

/* Adds one KS event item to a table, merging items of the same set */
static
NTSTATUS
PcEventTableAdd(
    _Inout_ PPC_EVENT_TABLE Table,
    _In_ const GUID *Set,
    _In_ const KSEVENT_ITEM *Item)
{
    PKSEVENT_SET Sets;
    PKSEVENT_ITEM Items;
    ULONG Index, SubIndex;

    for (Index = 0; Index < Table->SetCount; Index++)
    {
        if (IsEqualGUIDAligned(*Table->Sets[Index].Set, *Set))
            break;
    }

    if (Index == Table->SetCount)
    {
        Sets = (PKSEVENT_SET)AllocateItem(NonPagedPool, (Table->SetCount + 1) * sizeof(*Sets), TAG_PORTCLASS);
        if (!Sets)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (Table->Sets)
        {
            RtlCopyMemory(Sets, Table->Sets, Table->SetCount * sizeof(*Sets));
            FreeItem(Table->Sets, TAG_PORTCLASS);
        }
        Sets[Index].Set = Set;
        Table->Sets = Sets;
        Table->SetCount++;
    }

    for (SubIndex = 0; SubIndex < Table->Sets[Index].EventsCount; SubIndex++)
    {
        if (Table->Sets[Index].EventItem[SubIndex].EventId == Item->EventId)
            return STATUS_SUCCESS;
    }

    Items = (PKSEVENT_ITEM)AllocateItem(NonPagedPool, (SubIndex + 1) * sizeof(*Items), TAG_PORTCLASS);
    if (!Items)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Table->Sets[Index].EventItem)
    {
        RtlCopyMemory(Items, Table->Sets[Index].EventItem, SubIndex * sizeof(*Items));
        FreeItem((PVOID)Table->Sets[Index].EventItem, TAG_PORTCLASS);
    }
    Items[SubIndex] = *Item;
    Table->Sets[Index].EventItem = Items;
    Table->Sets[Index].EventsCount++;
    return STATUS_SUCCESS;
}

static
NTSTATUS
PcEventTableAddSets(
    _Inout_ PPC_EVENT_TABLE Table,
    _In_ ULONG SetCount,
    _In_reads_opt_(SetCount) const KSEVENT_SET *Sets)
{
    ULONG Index, SubIndex;
    NTSTATUS Status;

    for (Index = 0; Sets && Index < SetCount; Index++)
    {
        for (SubIndex = 0; SubIndex < Sets[Index].EventsCount; SubIndex++)
        {
            Status = PcEventTableAdd(Table, Sets[Index].Set, &Sets[Index].EventItem[SubIndex]);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }
    return STATUS_SUCCESS;
}

/* Every automation table event becomes a KS item whose handlers call the miniport */
static
NTSTATUS
PcEventTableAddAutomation(
    _Inout_ PPC_EVENT_TABLE Table,
    _In_opt_ const PCAUTOMATION_TABLE *Automation)
{
    const PCEVENT_ITEM *Item;
    KSEVENT_ITEM KsItem;
    ULONG Index;
    NTSTATUS Status;

    if (!Automation || !Automation->Events)
        return STATUS_SUCCESS;

    Item = Automation->Events;
    for (Index = 0; Index < Automation->EventCount; Index++)
    {
        if (Item->Set)
        {
            KsItem.EventId = Item->Id;
            KsItem.DataInput = sizeof(KSEVENTDATA);
            KsItem.ExtraEntryData = sizeof(PC_EVENT_ENTRY_DATA);
            KsItem.AddHandler = PcEventItemAdd;
            KsItem.RemoveHandler = PcEventItemRemove;
            KsItem.SupportHandler = PcEventItemSupport;
            Status = PcEventTableAdd(Table, Item->Set, &KsItem);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        Item = (const PCEVENT_ITEM *)((ULONG_PTR)Item + Automation->EventItemSize);
    }
    return STATUS_SUCCESS;
}

static
VOID
PcEventTableFree(
    _Inout_ PPC_EVENT_TABLE Table)
{
    ULONG Index;

    for (Index = 0; Index < Table->SetCount; Index++)
    {
        if (Table->Sets[Index].EventItem)
            FreeItem((PVOID)Table->Sets[Index].EventItem, TAG_PORTCLASS);
    }
    if (Table->Sets)
        FreeItem(Table->Sets, TAG_PORTCLASS);
    Table->Sets = NULL;
    Table->SetCount = 0;
}

/**
 * @brief
 * Builds the event sets of a subdevice: the filter's, the pins', and one table per node.
 * Sets the port passes in are part of the filter and pin tables.
 */
static
NTSTATUS
PcBuildEventTables(
    _Inout_ PSUBDEVICE_DESCRIPTOR Descriptor,
    _In_ ULONG EventSetCount,
    _In_reads_opt_(EventSetCount) const KSEVENT_SET *EventSet,
    _In_ PPCFILTER_DESCRIPTOR Filter)
{
    PC_EVENT_TABLE FilterEvents;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(&FilterEvents, sizeof(FilterEvents));
    Status = PcEventTableAddSets(&FilterEvents, EventSetCount, EventSet);
    if (NT_SUCCESS(Status))
        Status = PcEventTableAddAutomation(&FilterEvents, Filter->AutomationTable);
    Descriptor->EventSetCount = FilterEvents.SetCount;
    Descriptor->EventSet = FilterEvents.Sets;
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PcEventTableAddSets(&Descriptor->PinEvents, EventSetCount, EventSet);
    for (Index = 0; NT_SUCCESS(Status) && Index < Filter->PinCount && Filter->Pins; Index++)
    {
        Status = PcEventTableAddAutomation(&Descriptor->PinEvents,
            ((const PCPIN_DESCRIPTOR *)((ULONG_PTR)Filter->Pins + Index * Filter->PinSize))->AutomationTable);
    }
    if (!NT_SUCCESS(Status) || !Filter->NodeCount || !Filter->Nodes)
        return Status;

    Descriptor->NodeEvents = (PPC_EVENT_TABLE)AllocateItem(NonPagedPool, Filter->NodeCount * sizeof(PC_EVENT_TABLE), TAG_PORTCLASS);
    if (!Descriptor->NodeEvents)
        return STATUS_INSUFFICIENT_RESOURCES;
    Descriptor->NodeEventCount = Filter->NodeCount;

    for (Index = 0; NT_SUCCESS(Status) && Index < Filter->NodeCount; Index++)
    {
        Status = PcEventTableAddAutomation(&Descriptor->NodeEvents[Index],
            ((const PCNODE_DESCRIPTOR *)((ULONG_PTR)Filter->Nodes + Index * Filter->NodeSize))->AutomationTable);
    }
    return Status;
}

static
VOID
PcFreeEventTables(
    _Inout_ PSUBDEVICE_DESCRIPTOR Descriptor)
{
    PC_EVENT_TABLE FilterEvents;
    ULONG Index;

    FilterEvents.SetCount = Descriptor->EventSetCount;
    FilterEvents.Sets = Descriptor->EventSet;
    PcEventTableFree(&FilterEvents);
    Descriptor->EventSetCount = 0;
    Descriptor->EventSet = NULL;

    PcEventTableFree(&Descriptor->PinEvents);
    for (Index = 0; Index < Descriptor->NodeEventCount; Index++)
        PcEventTableFree(&Descriptor->NodeEvents[Index]);
    if (Descriptor->NodeEvents)
        FreeItem(Descriptor->NodeEvents, TAG_PORTCLASS);
    Descriptor->NodeEvents = NULL;
    Descriptor->NodeEventCount = 0;
}

/**
 * @brief
 * IOCTL_KS_ENABLE_EVENT on a filter or pin. Node requests use the node's table; KS then calls the
 * add handler, which hands the entry to the miniport.
 */
NTSTATUS
NTAPI
PcHandleEnableEventWithTable(
    IN PIRP Irp,
    IN PSUBDEVICE_DESCRIPTOR Descriptor)
{
    PPC_EVENT_TABLE Table;
    KSE_NODE Input;
    ULONG Length;
    NTSTATUS Status;

    Status = PcReadEventRequest(Irp, &Input, &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    KSEVENT_ITEM_IRP_STORAGE(Irp) = (PKSEVENT_ITEM)Descriptor;

    if (Input.Event.Flags & KSEVENT_TYPE_TOPOLOGY)
    {
        if (Length < sizeof(KSE_NODE))
            return STATUS_INVALID_BUFFER_SIZE;
        if (Input.NodeId >= Descriptor->NodeEventCount)
            return STATUS_INVALID_DEVICE_REQUEST;

        Table = &Descriptor->NodeEvents[Input.NodeId];
        return KsEnableEvent(Irp, Table->SetCount, Table->Sets, NULL, KSEVENTS_NONE, NULL);
    }

    if (Descriptor->PortPin)
        return KsEnableEvent(Irp, Descriptor->PinEvents.SetCount, Descriptor->PinEvents.Sets, NULL, KSEVENTS_NONE, NULL);
    return KsEnableEvent(Irp, Descriptor->EventSetCount, Descriptor->EventSet, NULL, KSEVENTS_NONE, NULL);
}

/* An object with its own list keeps its own events there; the miniport's go on the port list */
static
BOOL
PcHasOwnEventList(
    _In_ PSUBDEVICE_DESCRIPTOR Descriptor)
{
    return Descriptor->EventList && (!Descriptor->PortEvents || Descriptor->EventList != &Descriptor->PortEvents->List);
}

NTSTATUS
NTAPI
PcHandleDisableEventWithTable(
    IN PIRP Irp,
    IN PSUBDEVICE_DESCRIPTOR Descriptor)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    KSEVENT_ITEM_IRP_STORAGE(Irp) = (PKSEVENT_ITEM)Descriptor;

    /* No KSEVENTDATA means every event of the file */
    if (!IoStack->Parameters.DeviceIoControl.InputBufferLength)
    {
        PcFreeFileEvents(Descriptor, IoStack->FileObject);
        return STATUS_SUCCESS;
    }

    if (PcHasOwnEventList(Descriptor))
    {
        Status = KsDisableEvent(Irp, Descriptor->EventList, KSEVENTS_SPINLOCK, (PVOID)Descriptor->EventListLock);
        if (Status != STATUS_UNSUCCESSFUL)
            return Status;
    }
    if (Descriptor->PortEvents)
        Status = KsDisableEvent(Irp, &Descriptor->PortEvents->List, KSEVENTS_SPINLOCK, &Descriptor->PortEvents->Lock);
    return Status;
}

VOID
PcFreeFileEvents(
    _In_ PSUBDEVICE_DESCRIPTOR Descriptor,
    _In_ PFILE_OBJECT FileObject)
{
    if (PcHasOwnEventList(Descriptor))
        KsFreeEventList(FileObject, Descriptor->EventList, KSEVENTS_SPINLOCK, (PVOID)Descriptor->EventListLock);
    if (Descriptor->PortEvents)
        KsFreeEventList(FileObject, &Descriptor->PortEvents->List, KSEVENTS_SPINLOCK, &Descriptor->PortEvents->Lock);
}

/**
 * @brief
 * Event requests of a filter or pin; the caller completes the IRP unless this pends it.
 */
NTSTATUS
PcHandleEventIoctl(
    _In_ PIRP Irp,
    _In_ PSUBDEVICE_DESCRIPTOR Descriptor)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    if (IoStack->Parameters.DeviceIoControl.IoControlCode == IOCTL_KS_ENABLE_EVENT)
        return PcHandleEnableEventWithTable(Irp, Descriptor);
    return PcHandleDisableEventWithTable(Irp, Descriptor);
}

static
VOID
PcSignalEventList(
    _Inout_ PPC_EVENT_LIST EventList,
    _In_opt_ const GUID *Set,
    _In_ ULONG EventId,
    _In_ BOOL PinEvent,
    _In_ ULONG PinId,
    _In_ BOOL NodeEvent,
    _In_ ULONG NodeId)
{
    PPC_EVENT_ENTRY_DATA Data;
    PKSEVENT_ENTRY Entry;
    PLIST_ENTRY Link;
    KIRQL OldIrql;

    KeAcquireSpinLock(&EventList->Lock, &OldIrql);
    for (Link = EventList->List.Flink; Link != &EventList->List; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, KSEVENT_ENTRY, ListEntry);
        Data = (PPC_EVENT_ENTRY_DATA)(Entry + 1);

        if (Set && !IsEqualGUIDAligned(*Set, *Entry->EventSet->Set))
            continue;
        if (Entry->EventItem->EventId != EventId)
            continue;
        if ((PinEvent && Data->PinId != PinId) || (NodeEvent && Data->NodeId != NodeId))
            continue;
        KsGenerateEvent(Entry);
    }
    KeReleaseSpinLock(&EventList->Lock, OldIrql);
}

static
VOID
NTAPI
PcDeferredEventRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PPC_DEFERRED_EVENT Deferred = (PPC_DEFERRED_EVENT)DeferredContext;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (!Deferred || !SystemArgument1)
        return;

    PcSignalEventList((PPC_EVENT_LIST)SystemArgument1, Deferred->Set, Deferred->EventId,
                      Deferred->PinEvent, Deferred->PinId, Deferred->NodeEvent, Deferred->NodeId);
    InterlockedExchange(&Deferred->Busy, 0);
}

VOID
PcEventListInit(
    _Out_ PPC_EVENT_LIST EventList)
{
    ULONG Index;

    RtlZeroMemory(EventList, sizeof(*EventList));
    InitializeListHead(&EventList->List);
    KeInitializeSpinLock(&EventList->Lock);
    for (Index = 0; Index < PC_DEFERRED_EVENTS; Index++)
        KeInitializeDpc(&EventList->Deferred[Index].Dpc, PcDeferredEventRoutine, &EventList->Deferred[Index]);
}

VOID
PcEventListAdd(
    _Inout_ PPC_EVENT_LIST EventList,
    _In_opt_ PKSEVENT_ENTRY EventEntry)
{
    KIRQL OldIrql;

    if (!EventEntry)
        return;

    KeAcquireSpinLock(&EventList->Lock, &OldIrql);
    InsertTailList(&EventList->List, &EventEntry->ListEntry);
    KeReleaseSpinLock(&EventList->Lock, OldIrql);
}

/**
 * @brief
 * Signals the added events that match. Above DISPATCH_LEVEL the work goes to one of a few DPCs,
 * and is dropped when all of them are queued.
 */
VOID
PcEventListGenerate(
    _Inout_ PPC_EVENT_LIST EventList,
    _In_opt_ const GUID *Set,
    _In_ ULONG EventId,
    _In_ BOOL PinEvent,
    _In_ ULONG PinId,
    _In_ BOOL NodeEvent,
    _In_ ULONG NodeId)
{
    PPC_DEFERRED_EVENT Deferred;
    ULONG Index;

    if (KeGetCurrentIrql() <= DISPATCH_LEVEL)
    {
        PcSignalEventList(EventList, Set, EventId, PinEvent, PinId, NodeEvent, NodeId);
        return;
    }

    for (Index = 0; Index < PC_DEFERRED_EVENTS; Index++)
    {
        Deferred = &EventList->Deferred[Index];
        if (InterlockedCompareExchange(&Deferred->Busy, 1, 0) != 0)
            continue;

        Deferred->Set = Set;
        Deferred->EventId = EventId;
        Deferred->PinEvent = PinEvent;
        Deferred->PinId = PinId;
        Deferred->NodeEvent = NodeEvent;
        Deferred->NodeId = NodeId;
        KeInsertQueueDpc(&Deferred->Dpc, EventList, NULL);
        return;
    }
}

NTSTATUS
NTAPI
PcHandlePropertyWithTable(
    IN PIRP Irp,
    IN ULONG PropertySetCount,
    IN PKSPROPERTY_SET PropertySet,
    IN PSUBDEVICE_DESCRIPTOR SubDeviceDescriptor)
{
    PIO_STACK_LOCATION IoStack;

    // get current irp stack location
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    if (IoStack->Parameters.DeviceIoControl.InputBufferLength < sizeof(KSPROPERTY))
    {
        // certainly an invalid request
        return STATUS_INVALID_PARAMETER;
    }

    // store device descriptor
    KSPROPERTY_ITEM_IRP_STORAGE(Irp) = (PKSPROPERTY_ITEM)SubDeviceDescriptor;

    // then try KsPropertyHandler
    return KsPropertyHandler(Irp, PropertySetCount, PropertySet);
}

VOID
NTAPI
PcAcquireFormatResources(
    LONG Unknown,
    LONG Unknown2,
    LONG Unknown3,
    LONG Unknown4)
{
    UNIMPLEMENTED;
}

NTSTATUS
NTAPI
PropertyItemDispatch(
    IN PIRP Irp,
    IN PKSIDENTIFIER  Request,
    IN OUT PVOID  Data)
{
    PPCPROPERTY_REQUEST PropertyRequest;
    PSUBDEVICE_DESCRIPTOR Descriptor;
    PKSPROPERTY Property;
    PPCNODE_DESCRIPTOR NodeDescriptor;
    PKSNODEPROPERTY NodeProperty;
    PKSPROPERTY_SET PropertySet;
    PPCPROPERTY_ITEM PropertyItem;
    PPCAUTOMATION_TABLE NodeAutomation;
    PIO_STACK_LOCATION IoStack;
    ULONG InstanceSize, ValueSize, Index;
    PVOID Instance;
    NTSTATUS Status;

    // allocate a property request
    PropertyRequest = (PPCPROPERTY_REQUEST)AllocateItem(NonPagedPool, sizeof(PCPROPERTY_REQUEST), TAG_PORTCLASS);
    if (!PropertyRequest)
        return STATUS_INSUFFICIENT_RESOURCES;

    // grab device descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    // get current irp stack
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    // get input property request
    Property = (PKSPROPERTY)Request;

    // get property set
    PropertySet = (PKSPROPERTY_SET)KSPROPERTY_SET_IRP_STORAGE(Irp);

    // sanity check
    PC_ASSERT(Descriptor);

    // get instance / value size
    InstanceSize = IoStack->Parameters.DeviceIoControl.InputBufferLength;
    Instance = Request;
    ValueSize = IoStack->Parameters.DeviceIoControl.OutputBufferLength;

     // initialize property request
     PropertyRequest->MajorTarget = Descriptor->UnknownMiniport;
     PropertyRequest->MinorTarget = Descriptor->UnknownStream;
     PropertyRequest->Irp = Irp;
     PropertyRequest->Verb = Property->Flags;

    // check if this is filter / pin property request
    if (!(Property->Flags & KSPROPERTY_TYPE_TOPOLOGY))
    {
        // adjust input buffer size
        InstanceSize -= sizeof(KSPROPERTY);
        Instance = (PVOID)((ULONG_PTR)Instance + sizeof(KSPROPERTY));

        // filter / pin property request dont use node field
        PropertyRequest->Node = MAXULONG;
    }
    else
    {
        ASSERT(InstanceSize >= sizeof(KSNODEPROPERTY));
        // request is for a node
        InstanceSize -= sizeof(KSNODEPROPERTY);
        Instance = (PVOID)((ULONG_PTR)Instance + sizeof(KSNODEPROPERTY));

        // cast node property request
        NodeProperty = (PKSNODEPROPERTY)Request;

        // store node id
        PropertyRequest->Node = NodeProperty->NodeId;
    }

    // store instance size
    PropertyRequest->InstanceSize = InstanceSize;
    PropertyRequest->Instance = (InstanceSize != 0 ? Instance : NULL);

    // store value size
    PropertyRequest->ValueSize = ValueSize;
    PropertyRequest->Value = Data;

    // now scan the property set for the attached property set item stored in Relations member
    if (PropertySet && (!(Property->Flags & KSPROPERTY_TYPE_TOPOLOGY)))
    {
        // sanity check
        PC_ASSERT(IsEqualGUIDAligned(Property->Set, *PropertySet->Set));

        for(Index = 0; Index < PropertySet->PropertiesCount; Index++)
        {
            // check if they got the same property id
            if (PropertySet->PropertyItem[Index].PropertyId == Property->Id)
            {
                // found item
                PropertyRequest->PropertyItem = (const PCPROPERTY_ITEM*)PropertySet->PropertyItem[Index].Relations;

                // done
                break;
            }
        }
    }
    else
    {
        // is topology node id valid
        if (PropertyRequest->Node < Descriptor->DeviceDescriptor->NodeCount)
        {
            // get node descriptor
            NodeDescriptor = (PPCNODE_DESCRIPTOR)((ULONG_PTR)Descriptor->DeviceDescriptor->Nodes +
                                                  PropertyRequest->Node * Descriptor->DeviceDescriptor->NodeSize);

            // get node automation table
            NodeAutomation = (PPCAUTOMATION_TABLE)NodeDescriptor->AutomationTable;

            // has it got a automation table
            if (NodeAutomation)
            {
                // now scan the properties and check if it supports this request
                PropertyItem = (PPCPROPERTY_ITEM)NodeAutomation->Properties;
                for (Index = 0; Index < NodeAutomation->PropertyCount; Index++)
                {
                    // are they same property
                    if (IsEqualGUIDAligned(*PropertyItem->Set, Property->Set))
                    {
                        if (PropertyItem->Id == Property->Id)
                        {
                            // found match
                            PropertyRequest->PropertyItem = PropertyItem;
                            DPRINT("Using property item %p\n", PropertyItem);
                            // done
                            break;
                        }
                    }

                    // move to next property item
                    PropertyItem = (PPCPROPERTY_ITEM)((ULONG_PTR)PropertyItem + NodeAutomation->PropertyItemSize);
                }
            }
        }
    }

    if (PropertyRequest->PropertyItem && PropertyRequest->PropertyItem->Handler)
    {
        // now call the handler
        UNICODE_STRING GuidBuffer;
        RtlStringFromGUID(Property->Set, &GuidBuffer);
        DPRINT("Calling Verb %x Node %lu MajorTarget %p MinorTarget %p PropertySet %S PropertyId %lu PropertyFlags %lx InstanceSize %lu ValueSize %lu Handler %p PropertyRequest %p PropertyItemFlags %lx PropertyItemId %lu\n",
                PropertyRequest->Verb,
                PropertyRequest->Node, PropertyRequest->MajorTarget, PropertyRequest->MinorTarget, GuidBuffer.Buffer, Property->Id, Property->Flags, PropertyRequest->InstanceSize, PropertyRequest->ValueSize,
                PropertyRequest->PropertyItem->Handler, PropertyRequest, PropertyRequest->PropertyItem->Flags, PropertyRequest->PropertyItem->Id);
        RtlFreeUnicodeString(&GuidBuffer);

        _SEH2_TRY
        {
            Status = PropertyRequest->PropertyItem->Handler(PropertyRequest);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Fail the IRP */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        DPRINT("Status %lx ValueSize %lu Information %lu\n", Status, PropertyRequest->ValueSize, Irp->IoStatus.Information);
        Irp->IoStatus.Information = PropertyRequest->ValueSize;

        if (Status != STATUS_PENDING)
        {
            // free property request
            FreeItem(PropertyRequest, TAG_PORTCLASS);
        }
    }
    else
    {
        FreeItem(PropertyRequest, TAG_PORTCLASS);
        Status = STATUS_NOT_FOUND;
    }

    /* done */
    return Status;
}

NTSTATUS
PcAddToPropertyTable(
    IN PSUBDEVICE_DESCRIPTOR SubDeviceDescriptor,
    IN PPCPROPERTY_ITEM PropertyItem,
    IN ULONG bNode)
{
    ULONG bFound = FALSE;
    ULONG Index, PropertySetIndex, PropertySetItemIndex;
    PKSPROPERTY_SET NewPropertySet;
    PKSPROPERTY_ITEM FilterPropertyItem, NewFilterPropertyItem;
    LPGUID Guid;
    UNICODE_STRING GuidBuffer;

    ASSERT(PropertyItem->Set);
    RtlStringFromGUID(*PropertyItem->Set, &GuidBuffer);
    DPRINT("PcAddToPropertyTable Adding Item Set %S Id %lu Flags %lx\n", GuidBuffer.Buffer, PropertyItem->Id, PropertyItem->Flags);
    RtlFreeUnicodeString(&GuidBuffer);

    //DPRINT1("FilterPropertySetCount %lu\n", SubDeviceDescriptor->FilterPropertySetCount);
    // first step check if the property set is present already
    for(Index = 0; Index < SubDeviceDescriptor->FilterPropertySetCount; Index++)
    {

		//RtlStringFromGUID(*SubDeviceDescriptor->FilterPropertySet[Index].Set, &GuidBuffer);
        //DPRINT1("FilterProperty Set %S PropertyCount %lu\n", GuidBuffer.Buffer, SubDeviceDescriptor->FilterPropertySet[Index].PropertiesCount);
        if (IsEqualGUIDAligned(*SubDeviceDescriptor->FilterPropertySet[Index].Set, *PropertyItem->Set))
        {
            // property set is already present
            bFound = TRUE;
            PropertySetIndex = Index;

            // break out
            break;
        }
    }

    // is the property set present
    if (!bFound)
    {
        // need to allocate a property set
        NewPropertySet = (PKSPROPERTY_SET)AllocateItem(NonPagedPool, (SubDeviceDescriptor->FilterPropertySetCount + 1) * sizeof(KSPROPERTY_SET), TAG_PORTCLASS);
        if (!NewPropertySet)
        {
            // out of memory
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        // need to allocate property set guid
        Guid = (LPGUID)AllocateItem(NonPagedPool, sizeof(GUID), TAG_PORTCLASS);
        if (!Guid)
        {
            // out of memory
            FreeItem(NewPropertySet, TAG_PORTCLASS);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        // are any existing property sets
        if (SubDeviceDescriptor->FilterPropertySetCount)
        {
            // copy property sets
            RtlMoveMemory(NewPropertySet, SubDeviceDescriptor->FilterPropertySet, SubDeviceDescriptor->FilterPropertySetCount * sizeof(KSPROPERTY_SET));

            // release memory
            FreeItem(SubDeviceDescriptor->FilterPropertySet, TAG_PORTCLASS);
        }

        // store new property set descriptors
        SubDeviceDescriptor->FilterPropertySet = NewPropertySet;

        // store index
        PropertySetIndex = SubDeviceDescriptor->FilterPropertySetCount;

        // increment property set count
        SubDeviceDescriptor->FilterPropertySetCount++;

        // copy property guid
        RtlMoveMemory(Guid, PropertyItem->Set, sizeof(GUID));

        // initialize property set
        SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].Set = Guid;
        SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount = 0;
    }

    // as the property set has been identified, now search for duplicate property set item entries
    FilterPropertyItem = (PKSPROPERTY_ITEM)SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertyItem;
    bFound = FALSE;

    for(Index = 0; Index < SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount; Index++)
    {
        // now search for an equal property set item
        if (FilterPropertyItem->PropertyId == PropertyItem->Id)
        {
            // found existing property set item
            bFound = TRUE;
            PropertySetItemIndex = Index;
            break;
        }

        // move to next entry
        FilterPropertyItem++;
    }

    if (!bFound)
    {
        // need to allocate memory for new property set item
        NewFilterPropertyItem = (PKSPROPERTY_ITEM)AllocateItem(NonPagedPool, (SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount + 1) * sizeof(KSPROPERTY_ITEM), TAG_PORTCLASS);
        if (!NewFilterPropertyItem)
        {
            // out of memory
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        // are any existing property set items
        if (SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount)
        {
            // copy property item sets
            RtlMoveMemory(NewFilterPropertyItem,
                          (PVOID)SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertyItem,
                          SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount * sizeof(KSPROPERTY_ITEM));

            // release old descriptors
            FreeItem((PVOID)SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertyItem, TAG_PORTCLASS);
        }

        // store new descriptor
        SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertyItem = NewFilterPropertyItem;

        // store index
        PropertySetItemIndex = SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount;

        // increment property item set count
        SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertiesCount++;

        // now initialize property item
        FilterPropertyItem = (PKSPROPERTY_ITEM)&SubDeviceDescriptor->FilterPropertySet[PropertySetIndex].PropertyItem[PropertySetItemIndex];
        FilterPropertyItem->PropertyId = PropertyItem->Id;
        FilterPropertyItem->MinProperty = sizeof(KSPROPERTY);
        FilterPropertyItem->MinData = 0;

        // are any set operations supported
        if (PropertyItem->Flags & PCPROPERTY_ITEM_FLAG_SET)
        {
            // setup handler
            FilterPropertyItem->SetPropertyHandler = PropertyItemDispatch;
        }

        // are get operations supported
        if (PropertyItem->Flags & PCPROPERTY_ITEM_FLAG_GET)
        {
            // setup handler
            FilterPropertyItem->GetPropertyHandler = PropertyItemDispatch;
        }

        // are basic support operations supported
        if (PropertyItem->Flags & PCPROPERTY_ITEM_FLAG_BASICSUPPORT)
        {
            // setup handler
            FilterPropertyItem->SupportHandler = PropertyItemDispatch;
        }

        if (!bNode)
        {
            // store property item in relations
            // only store property item of filter properties / pin properties
            // because filter & pin properties do not require a specific context
            // on the other hand node properties are specifically bound to a node

            FilterPropertyItem->Relations = (const KSPROPERTY*)PropertyItem;
        }
    }
    else
    {
        // property set item handler already present
        DPRINT("Property set item handler is already present\n");
    }

    // done
    return STATUS_SUCCESS;
}

NTSTATUS
PcCaptureFormat(
    LONG Unknown,
    LONG Unknown2,
    LONG Unknown3,
    LONG Unknown4)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

#if DBG
VOID
DumpAutomationTable(
    IN PPCAUTOMATION_TABLE AutomationTable,
    IN LPCWSTR DebugPrefix,
    IN LPCWSTR DebugIndentation)
{
    PPCPROPERTY_ITEM PropertyItem;
    PPCEVENT_ITEM EventItem;
    PPCMETHOD_ITEM MethodItem;
    ULONG Index;
    UNICODE_STRING GuidString;

    if (!AutomationTable)
    {
        // no table
        return;
    }

    DPRINT("=====================================================================\n");
    DPRINT("%S%S AutomationTable %p\n", DebugIndentation, DebugPrefix, AutomationTable);
    DPRINT("%S%S PropertyCount %lu\n", DebugIndentation, DebugPrefix, AutomationTable->PropertyCount);
    DPRINT("%S%S EventCount %lu\n", DebugIndentation, DebugPrefix, AutomationTable->EventCount);
    DPRINT("%S%S MethodCount %lu\n", DebugIndentation, DebugPrefix, AutomationTable->MethodCount);

    // print properties
    if (AutomationTable->PropertyCount)
    {
        if (AutomationTable->PropertyItemSize >= sizeof(PCPROPERTY_ITEM))
        {
            // get property item
            PropertyItem = (PPCPROPERTY_ITEM)AutomationTable->Properties;

            // sanity check
            ASSERT(PropertyItem);

            // display all properties associated
            for (Index = 0; Index < AutomationTable->PropertyCount; Index++)
            {
                // convert to printable string
                RtlStringFromGUID(*PropertyItem->Set, &GuidString);
                DPRINT("%SPropertyItemIndex %lu %p GUID %S Id %u Flags %x\n", DebugIndentation, Index, PropertyItem, GuidString.Buffer, PropertyItem->Id, PropertyItem->Flags);
                RtlFreeUnicodeString(&GuidString);
                // move to next item
                PropertyItem = (PPCPROPERTY_ITEM)((ULONG_PTR)PropertyItem + AutomationTable->PropertyItemSize);
            }

        }
        else
        {
            DPRINT1("DRIVER BUG: property item must be at least %lu but got %lu\n", sizeof(PCPROPERTY_ITEM), AutomationTable->PropertyItemSize);
        }
    }

    // print events
    if (AutomationTable->EventCount)
    {
        if (AutomationTable->EventItemSize >= sizeof(PCEVENT_ITEM))
        {
            // get first event item
            EventItem = (PPCEVENT_ITEM)AutomationTable->Events;

            // sanity check
            ASSERT(EventItem);

            for (Index = 0; Index < AutomationTable->EventCount; Index++)
            {
                // convert to printable string
                RtlStringFromGUID(*EventItem->Set, &GuidString);
                DPRINT("%SEventItemIndex %lu %p GUID %S Id %u Flags %x\n", DebugIndentation, Index, EventItem, GuidString.Buffer, EventItem->Id, EventItem->Flags);
                RtlFreeUnicodeString(&GuidString);

                // move to next item
                EventItem = (PPCEVENT_ITEM)((ULONG_PTR)EventItem + AutomationTable->EventItemSize);
            }
        }
        else
        {
            DPRINT1("DRIVER BUG: event item must be at least %lu but got %lu\n", sizeof(PCEVENT_ITEM), AutomationTable->EventItemSize);
        }
    }

    // print methods
    if (AutomationTable->MethodCount)
    {
       if (AutomationTable->MethodItemSize >= sizeof(PCMETHOD_ITEM))
       {
            // get first event item
            MethodItem = (PPCMETHOD_ITEM)AutomationTable->Methods;

            // sanity check
            ASSERT(MethodItem);

            for (Index = 0; Index < AutomationTable->MethodCount; Index++)
            {
                // convert to printable string
                RtlStringFromGUID(*MethodItem->Set, &GuidString);
                DPRINT("%SMethodItemIndex %lu %p GUID %S Id %u Flags %x\n", DebugIndentation, Index, MethodItem, GuidString.Buffer, MethodItem->Id, MethodItem->Flags);
                RtlFreeUnicodeString(&GuidString);

                // move to next item
                MethodItem = (PPCMETHOD_ITEM)((ULONG_PTR)MethodItem + AutomationTable->MethodItemSize);
            }

       }
       else
       {
           DPRINT1("DRIVER BUG: method item must be at least %lu but got %lu\n", sizeof(PCEVENT_ITEM), AutomationTable->MethodItemSize);
       }
    }
    DPRINT("=====================================================================\n");
}

VOID
DumpFilterDescriptor(
    IN PPCFILTER_DESCRIPTOR FilterDescription)
{
    ULONG Index;
    WCHAR Buffer[30];
    UNICODE_STRING GuidString;
    PPCPIN_DESCRIPTOR PinDescriptor;
    PPCNODE_DESCRIPTOR NodeDescriptor;

    DPRINT("======================\n");
    DPRINT("Descriptor Automation Table %p\n",FilterDescription->AutomationTable);
    DPRINT("PinCount %lu PinSize %lu StandardSize %lu\n", FilterDescription->PinCount, FilterDescription->PinSize, sizeof(PCPIN_DESCRIPTOR));
    DPRINT("NodeCount %lu NodeSize %lu StandardSize %lu\n", FilterDescription->NodeCount, FilterDescription->NodeSize, sizeof(PCNODE_DESCRIPTOR));

    // dump filter description table
    DumpAutomationTable((PPCAUTOMATION_TABLE)FilterDescription->AutomationTable, L"Filter", L"");

    if (FilterDescription->PinCount)
    {
        if (FilterDescription->PinSize >= sizeof(PCPIN_DESCRIPTOR))
        {
            // get first pin
            PinDescriptor = (PPCPIN_DESCRIPTOR)FilterDescription->Pins;

            // sanity check
            ASSERT(PinDescriptor);

            for (Index = 0; Index < FilterDescription->PinCount; Index++)
            {
               // print prefix
               _swprintf(Buffer, L"PinIndex %lu", Index);

               DPRINT("PinIndex %lu\n", Index);
               DPRINT("DataFlow %lu, Communication %lu\n",
                   PinDescriptor->KsPinDescriptor.DataFlow, PinDescriptor->KsPinDescriptor.Communication);
               if (PinDescriptor->KsPinDescriptor.Category)
               {
                   RtlStringFromGUID(*PinDescriptor->KsPinDescriptor.Category, &GuidString);
                   DPRINT("Category %S\n", GuidString.Buffer);
                   RtlFreeUnicodeString(&GuidString);
               }
               if (PinDescriptor->KsPinDescriptor.Name)
               {
                   RtlStringFromGUID(*PinDescriptor->KsPinDescriptor.Name, &GuidString);
                   DPRINT("Name %S\n", GuidString.Buffer);
                   RtlFreeUnicodeString(&GuidString);
               }

               // dump automation table
               DumpAutomationTable((PPCAUTOMATION_TABLE)PinDescriptor->AutomationTable, Buffer, L"    ");

               // move to next pin descriptor
               PinDescriptor = (PPCPIN_DESCRIPTOR)((ULONG_PTR)PinDescriptor + FilterDescription->PinSize);
            }
        }
        else
        {
            DPRINT1("DRIVER BUG: pin size smaller than minimum size\n");
        }
    }

    DPRINT("=====================================================================\n");

    if (FilterDescription->Nodes)
    {
        if (FilterDescription->NodeSize >= sizeof(PCNODE_DESCRIPTOR))
        {
            // get first descriptor
            NodeDescriptor = (PPCNODE_DESCRIPTOR)FilterDescription->Nodes;

            // sanity check
            ASSERT(NodeDescriptor);

            for (Index = 0; Index < FilterDescription->NodeCount; Index++)
            {
                // print prefix
                _swprintf(Buffer, L"NodeIndex %lu", Index);

                DPRINT("NodeIndex %lu\n", Index);
                if (NodeDescriptor->Type)
                {
                    RtlStringFromGUID(*NodeDescriptor->Type, &GuidString);
                    DPRINT("Type %S\n", GuidString.Buffer);
                    RtlFreeUnicodeString(&GuidString);
                }
                if (NodeDescriptor->Name)
                {
                    RtlStringFromGUID(*NodeDescriptor->Name, &GuidString);
                    DPRINT("Name %S\n", GuidString.Buffer);
                    RtlFreeUnicodeString(&GuidString);
                }

                // dump automation table
                DumpAutomationTable((PPCAUTOMATION_TABLE)NodeDescriptor->AutomationTable, Buffer, L"    ");

                // move to next node descriptor
                NodeDescriptor = (PPCNODE_DESCRIPTOR)((ULONG_PTR)NodeDescriptor + FilterDescription->NodeSize);
            }
        }
        else
        {
            DPRINT1("DRIVER BUG: node size smaller than standard descriptor size\n");
        }
    }

    DPRINT("ConnectionCount: %lu\n", FilterDescription->ConnectionCount);

    if (FilterDescription->ConnectionCount)
    {
        DPRINT("------ Start of Nodes Connections ----------------\n");
        for (Index = 0; Index < FilterDescription->ConnectionCount; Index++)
        {
            DPRINT("Index %lu FromNode %ld FromPin %ld -> ToNode %ld ToPin %ld\n", Index,
                                                                                   FilterDescription->Connections[Index].FromNode,
                                                                                   FilterDescription->Connections[Index].FromNodePin,
                                                                                   FilterDescription->Connections[Index].ToNode,
                                                                                   FilterDescription->Connections[Index].ToNodePin);
        }
        DPRINT("------ End of Nodes Connections ----------------\n");
    }
    DPRINT("======================\n");
}
#endif // DBG

NTSTATUS
NTAPI
PcCreateSubdeviceDescriptor(
    OUT SUBDEVICE_DESCRIPTOR ** OutSubdeviceDescriptor,
    IN ULONG InterfaceCount,
    IN GUID * InterfaceGuids,
    IN ULONG IdentifierCount,
    IN KSIDENTIFIER *Identifier,
    IN ULONG FilterPropertiesCount,
    IN KSPROPERTY_SET * FilterProperties,
    IN ULONG Unknown1,
    IN ULONG Unknown2,
    IN ULONG PinPropertiesCount,
    IN KSPROPERTY_SET * PinProperties,
    IN ULONG EventSetCount,
    IN KSEVENT_SET * EventSet,
    IN PPCFILTER_DESCRIPTOR FilterDescription)
{
    SUBDEVICE_DESCRIPTOR * Descriptor;
    ULONG Index, SubIndex;
    NTSTATUS Status = STATUS_INSUFFICIENT_RESOURCES;
    PPCPIN_DESCRIPTOR SrcDescriptor;
    PPCNODE_DESCRIPTOR NodeDescriptor;
    PPCPROPERTY_ITEM PropertyItem;

    // allocate subdevice descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)AllocateItem(NonPagedPool, sizeof(SUBDEVICE_DESCRIPTOR), TAG_PORTCLASS);
    if (!Descriptor)
        return STATUS_INSUFFICIENT_RESOURCES;

    // initialize physical / symbolic link connection list
    InitializeListHead(&Descriptor->SymbolicLinkList);
    InitializeListHead(&Descriptor->PhysicalConnectionList);

    // Add driver category guids
    Descriptor->Interfaces = (GUID*)AllocateItem(NonPagedPool, sizeof(GUID) * (InterfaceCount + FilterDescription->CategoryCount), TAG_PORTCLASS);
    if (!Descriptor->Interfaces)
        goto cleanup;

    // copy interface guids
    RtlCopyMemory(Descriptor->Interfaces, InterfaceGuids, sizeof(GUID) * InterfaceCount);
    RtlCopyMemory(
        &Descriptor->Interfaces[InterfaceCount], FilterDescription->Categories,
        sizeof(GUID) * FilterDescription->CategoryCount);

    Descriptor->InterfaceCount = InterfaceCount + FilterDescription->CategoryCount;

#if DBG
    DumpFilterDescriptor(FilterDescription);
#endif

    // are any property sets supported by the portcls
    if (FilterPropertiesCount)
    {
       // first allocate filter properties set
       Descriptor->FilterPropertySet = (PKSPROPERTY_SET)AllocateItem(NonPagedPool, sizeof(KSPROPERTY_SET) * FilterPropertiesCount, TAG_PORTCLASS);
       if (! Descriptor->FilterPropertySet)
           goto cleanup;

       // now copy all filter property sets
       Descriptor->FilterPropertySetCount = FilterPropertiesCount;
       for(Index = 0; Index < FilterPropertiesCount; Index++)
       {
           // copy property set
           RtlMoveMemory(&Descriptor->FilterPropertySet[Index], &FilterProperties[Index], sizeof(KSPROPERTY_SET));

           if (Descriptor->FilterPropertySet[Index].PropertiesCount)
           {
               // copy property items to make sure they are dynamically allocated
               Descriptor->FilterPropertySet[Index].PropertyItem = (PKSPROPERTY_ITEM)AllocateItem(NonPagedPool, FilterProperties[Index].PropertiesCount * sizeof(KSPROPERTY_ITEM), TAG_PORTCLASS);
               if (!Descriptor->FilterPropertySet[Index].PropertyItem)
               {
                   // no memory
                   goto cleanup;
               }

               // copy filter property items
               RtlMoveMemory((PVOID)Descriptor->FilterPropertySet[Index].PropertyItem, FilterProperties[Index].PropertyItem, FilterProperties[Index].PropertiesCount * sizeof(KSPROPERTY_ITEM));
           }
       }
    }

    // now check if the filter descriptor supports filter properties
    if (FilterDescription->AutomationTable)
    {
        // get first entry
        PropertyItem = (PPCPROPERTY_ITEM)FilterDescription->AutomationTable->Properties;

        // copy driver filter property sets
        for(Index = 0; Index < FilterDescription->AutomationTable->PropertyCount; Index++)
        {
            // add the property item
            Status = PcAddToPropertyTable(Descriptor, PropertyItem, FALSE);

            // check for success
            if (Status != STATUS_SUCCESS)
            {
                // goto cleanup
                goto cleanup;
            }

            // move to next entry
            PropertyItem = (PPCPROPERTY_ITEM)((ULONG_PTR)PropertyItem + FilterDescription->AutomationTable->PropertyItemSize);
        }
    }

    // check if the filter has pins
    if (FilterDescription->PinCount)
    {
        // allocate pin factory descriptors
        Descriptor->Factory.KsPinDescriptor = (PKSPIN_DESCRIPTOR)AllocateItem(NonPagedPool, sizeof(KSPIN_DESCRIPTOR) * FilterDescription->PinCount, TAG_PORTCLASS);
        if (!Descriptor->Factory.KsPinDescriptor)
            goto cleanup;

        // allocate pin instance info
        Descriptor->Factory.Instances = (PPIN_INSTANCE_INFO)AllocateItem(NonPagedPool, FilterDescription->PinCount * sizeof(PIN_INSTANCE_INFO), TAG_PORTCLASS);
        if (!Descriptor->Factory.Instances)
            goto cleanup;

        // initialize pin factory descriptor
        Descriptor->Factory.PinDescriptorCount = FilterDescription->PinCount;
        Descriptor->Factory.PinDescriptorSize = sizeof(KSPIN_DESCRIPTOR);

        // grab first entry
        SrcDescriptor = (PPCPIN_DESCRIPTOR)FilterDescription->Pins;

        // copy pin factories
        for(Index = 0; Index < FilterDescription->PinCount; Index++)
        {
            // copy pin descriptor
            RtlMoveMemory(&Descriptor->Factory.KsPinDescriptor[Index], &SrcDescriptor->KsPinDescriptor, sizeof(KSPIN_DESCRIPTOR));

            // initialize pin factory instance data
            Descriptor->Factory.Instances[Index].CurrentPinInstanceCount = 0;
            Descriptor->Factory.Instances[Index].MaxFilterInstanceCount = SrcDescriptor->MaxFilterInstanceCount;
            Descriptor->Factory.Instances[Index].MaxGlobalInstanceCount = SrcDescriptor->MaxGlobalInstanceCount;
            Descriptor->Factory.Instances[Index].MinFilterInstanceCount = SrcDescriptor->MinFilterInstanceCount;

            // check if the descriptor has an automation table
            if (SrcDescriptor->AutomationTable)
            {
                // it has, grab first entry
                PropertyItem = (PPCPROPERTY_ITEM)SrcDescriptor->AutomationTable->Properties;

                // now add all supported property items
                for(SubIndex = 0; SubIndex < SrcDescriptor->AutomationTable->PropertyCount; SubIndex++)
                {
                    // add the property item to the table
                    Status = PcAddToPropertyTable(Descriptor, PropertyItem, FALSE);

                    // check for success
                    if (Status != STATUS_SUCCESS)
                    {
                        // goto cleanup
                        goto cleanup;
                    }

                    // move to next entry
                    PropertyItem = (PPCPROPERTY_ITEM)((ULONG_PTR)PropertyItem + SrcDescriptor->AutomationTable->PropertyItemSize);
                }
            }

            // move to next entry
            SrcDescriptor = (PPCPIN_DESCRIPTOR)((ULONG_PTR)SrcDescriptor + FilterDescription->PinSize);
        }
    }

    // allocate topology descriptor
    Descriptor->Topology = (PKSTOPOLOGY)AllocateItem(NonPagedPool, sizeof(KSTOPOLOGY), TAG_PORTCLASS);
    if (!Descriptor->Topology)
        goto cleanup;

    // are there any connections
    if (FilterDescription->ConnectionCount)
    {
        // allocate connection descriptor
        Descriptor->Topology->TopologyConnections = (PKSTOPOLOGY_CONNECTION)AllocateItem(NonPagedPool, sizeof(KSTOPOLOGY_CONNECTION) * FilterDescription->ConnectionCount, TAG_PORTCLASS);
        if (!Descriptor->Topology->TopologyConnections)
            goto cleanup;

        // copy connection descriptor
        RtlMoveMemory((PVOID)Descriptor->Topology->TopologyConnections, FilterDescription->Connections, FilterDescription->ConnectionCount * sizeof(PCCONNECTION_DESCRIPTOR));

        // store connection count
        Descriptor->Topology->TopologyConnectionsCount = FilterDescription->ConnectionCount;
    }

    // does the filter have nodes
    if (FilterDescription->NodeCount)
    {
        // allocate topology node types array
        Descriptor->Topology->TopologyNodes = (const GUID *)AllocateItem(NonPagedPool, sizeof(GUID) * FilterDescription->NodeCount, TAG_PORTCLASS);
        if (!Descriptor->Topology->TopologyNodes)
            goto cleanup;

        // allocate topology node names array
        Descriptor->Topology->TopologyNodesNames = (const GUID *)AllocateItem(NonPagedPool, sizeof(GUID) * FilterDescription->NodeCount, TAG_PORTCLASS);
        if (!Descriptor->Topology->TopologyNodesNames)
            goto cleanup;

        // grab first entry
       NodeDescriptor = (PPCNODE_DESCRIPTOR)FilterDescription->Nodes;

       // iterate all nodes and copy node types / names and node properties
        for(Index = 0; Index < FilterDescription->NodeCount; Index++)
        {
            // does it have a type
            if (NodeDescriptor->Type)
            {
                // copy node type
                RtlMoveMemory((PVOID)&Descriptor->Topology->TopologyNodes[Index], NodeDescriptor->Type, sizeof(GUID));
            }

            // does it have a node name
            if (NodeDescriptor->Name)
            {
                // copy node name
                RtlMoveMemory((PVOID)&Descriptor->Topology->TopologyNodesNames[Index], NodeDescriptor->Name, sizeof(GUID));
            }

            // check if has an automation table
            if (NodeDescriptor->AutomationTable)
            {
                // grab first entry
                PropertyItem = (PPCPROPERTY_ITEM)NodeDescriptor->AutomationTable->Properties;

                // copy all node properties into the global property set
                for(SubIndex = 0; SubIndex < NodeDescriptor->AutomationTable->PropertyCount; SubIndex++)
                {
                    // add to property set
                    Status = PcAddToPropertyTable(Descriptor, PropertyItem, TRUE);

                    // check for success
                    if (Status != STATUS_SUCCESS)
                    {
                        // failed
                        goto cleanup;
                    }

                    // move to next property item
                    PropertyItem = (PPCPROPERTY_ITEM)((ULONG_PTR)PropertyItem + NodeDescriptor->AutomationTable->PropertyItemSize);
                }
            }

            // move to next descriptor
            NodeDescriptor = (PPCNODE_DESCRIPTOR)((ULONG_PTR)NodeDescriptor + FilterDescription->NodeSize);
        }

        // now store the topology node count
        Descriptor->Topology->TopologyNodesCount = FilterDescription->NodeCount;
    }

    // event sets of the port and of the miniport's automation tables
    Status = PcBuildEventTables(Descriptor, EventSetCount, EventSet, FilterDescription);
    if (!NT_SUCCESS(Status))
        goto cleanup;
    Descriptor->PinId = MAXULONG;

    // store descriptor
    Descriptor->DeviceDescriptor = FilterDescription;

    // store result
    *OutSubdeviceDescriptor = Descriptor;
    // done
    return STATUS_SUCCESS;

cleanup:
    /* A failed allocation can follow a table add that succeeded */
    if (NT_SUCCESS(Status))
        Status = STATUS_INSUFFICIENT_RESOURCES;

    if (Descriptor)
    {
        PcFreeEventTables(Descriptor);

        if (Descriptor->Interfaces)
            FreeItem(Descriptor->Interfaces, TAG_PORTCLASS);

        if (Descriptor->Factory.KsPinDescriptor)
            FreeItem(Descriptor->Factory.KsPinDescriptor, TAG_PORTCLASS);

        FreeItem(Descriptor, TAG_PORTCLASS);
    }
    return Status;
}

NTSTATUS
NTAPI
PcValidateConnectRequest(
    IN PIRP Irp,
    IN KSPIN_FACTORY * Factory,
    OUT PKSPIN_CONNECT * Connect)
{
    return KsValidateConnectRequest(Irp, Factory->PinDescriptorCount, Factory->KsPinDescriptor, Connect);
}
