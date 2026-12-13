/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Feature configuration manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#include <featcfg.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

#define TAG_CM_FEATURE              'cFmC'

/* Reports wait here until a worker hands them to their targets */
#define CMP_FEATURE_USAGE_QUEUE     64

/* Priorities only the system itself may set */
#define CMP_FEATURE_FIXED_PRIORITIES \
    ((1 << FeatureConfigurationPriorityImageDefault) | \
     (1 << FeatureConfigurationPriorityEKB) | \
     (1 << FeatureConfigurationPriorityReserved3) | \
     (1 << FeatureConfigurationPrioritySecurity) | \
     (1 << FeatureConfigurationPriorityImageOverride))

/* Rights checked before a configuration or subscription change */
#define CMP_FEATURE_UPDATE_CONFIGURATION    0x0001
#define CMP_FEATURE_UPDATE_SUBSCRIPTIONS    0x0002

/* An immutable set of tables readers can keep while writers replace it */
typedef struct _CMP_FEATURE_STORE
{
    volatile LONG ReferenceCount;
    RTL_FEATURE_CHANGE_STAMP ChangeStamp;
    RTL_FEATURE_BUFFER Buffers[SystemFeatureConfigurationSectionTypeCount];
} CMP_FEATURE_STORE, *PCMP_FEATURE_STORE;

/* The section user mode maps for one table */
typedef struct _CMP_FEATURE_SECTION
{
    RTL_FEATURE_CHANGE_STAMP ChangeStamp;
    PVOID SectionObject;
    SIZE_T Size;
} CMP_FEATURE_SECTION, *PCMP_FEATURE_SECTION;

typedef struct _CMP_FEATURE_CALLBACK
{
    LIST_ENTRY Link;
    WORK_QUEUE_ITEM WorkItem;
    PRTL_FEATURE_CONFIGURATION_CHANGE_CALLBACK Callback;
    PVOID Context;
    volatile LONG Pending;
    volatile LONG References;
    FAST_MUTEX CallLock;
    KEVENT Drained;
} CMP_FEATURE_CALLBACK, *PCMP_FEATURE_CALLBACK;

/* Growable list of 16 byte records used while reading the registry */
typedef struct _CMP_FEATURE_ARRAY
{
    PUCHAR Records;
    ULONG Count;
    ULONG Capacity;
} CMP_FEATURE_ARRAY, *PCMP_FEATURE_ARRAY;

static const GENERIC_MAPPING CmpFeatureUpdateMapping =
{
    STANDARD_RIGHTS_READ,
    STANDARD_RIGHTS_WRITE | CMP_FEATURE_UPDATE_CONFIGURATION | CMP_FEATURE_UPDATE_SUBSCRIPTIONS,
    STANDARD_RIGHTS_EXECUTE,
    STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | CMP_FEATURE_UPDATE_CONFIGURATION | CMP_FEATURE_UPDATE_SUBSCRIPTIONS
};

static const WCHAR CmpFeatureUpdateSddl[] = L"O:SYG:SYD:(A;;GA;;;SY)(A;;GA;;;BA)";

static const WCHAR CmpFeatureSectionSddl[] =
    L"O:SYG:SYD:(A;;GR;;;SY)(A;;GR;;;BA)(A;;GR;;;IU)(A;;GR;;;AU)(A;;GR;;;AC)"
    L"(A;;GR;;;S-1-5-32-1045063015-423899465-3012769174-65638258-1865874412-2349348127-763856749-1075684855)"
    L"(A;;GR;;;S-1-15-3-1024-1045063015-423899465-3012769174-65638258-1865874412-2349348127-763856749-1075684855)"
    L"(A;;GR;;;S-1-5-80-2970612574-78537857-698502321-558674196-1451644582)"
    L"(A;;GR;;;S-1-15-3-1024-1502825166-1963708345-2616377461-2562897074-4192028372-3968301570-1997628692-1435953622)"
    L"(A;;GR;;;S-1-15-3-1024-1065365936-1281604716-3511738428-1654721687-432734479-3232135806-4053264122-3456934681)"
    L"(A;;GR;;;S-1-15-3-1024-3153509613-960666767-3724611135-2725662640-12138253-543910227-1950414635-4190290187)";

/* Readers take the store under the spin lock, so lookups work at DISPATCH_LEVEL */
static KSPIN_LOCK CmpFeatureStoreLock;
static PCMP_FEATURE_STORE CmpFeatureStore;
static const RTL_FEATURE_BUFFER CmpFeatureEmptyBuffers[SystemFeatureConfigurationSectionTypeCount];

/* Writers hold this exclusive; section queries hold it shared */
static EX_PUSH_LOCK CmpFeatureLock;
static CMP_FEATURE_SECTION CmpFeatureSections[SystemFeatureConfigurationSectionTypeCount];
static RTL_FEATURE_CHANGE_STAMP CmpFeatureChangeStamp;
static PSECURITY_DESCRIPTOR CmpFeatureSectionSd;
static PSECURITY_DESCRIPTOR CmpFeatureUpdateSd;

static EX_PUSH_LOCK CmpFeatureCallbackLock;
static LIST_ENTRY CmpFeatureCallbackList = {&CmpFeatureCallbackList, &CmpFeatureCallbackList};

static KSPIN_LOCK CmpFeatureUsageLock;
static RTL_FEATURE_USAGE_REPORT CmpFeatureUsageQueue[CMP_FEATURE_USAGE_QUEUE];
static ULONG CmpFeatureUsageCount;
static BOOLEAN CmpFeatureUsageReady;
static BOOLEAN CmpFeatureUsageQueued;
static WORK_QUEUE_ITEM CmpFeatureUsageWorkItem;

/* The stamp is appended after the Windows 7 layout of the shared page */
C_ASSERT(FIELD_OFFSET(KUSER_SHARED_DATA, FeatureConfigurationChangeStamp) == 0x728);

/* PRIVATE FUNCTIONS **********************************************************/

static
RTL_FEATURE_CHANGE_STAMP
CmpNextFeatureStamp(
    _In_ RTL_FEATURE_CHANGE_STAMP Stamp)
{
    /* Zero means never seen, so the stamp wraps to one */
    Stamp++;
    return Stamp ? Stamp : 1;
}

static
VOID
CmpWriteFeatureStamp(
    _In_ RTL_FEATURE_CHANGE_STAMP Stamp)
{
    volatile KSYSTEM_TIME *Shared = &SharedUserData->FeatureConfigurationChangeStamp;

    CmpFeatureChangeStamp = Stamp;

    Shared->High2Time = (LONG)(Stamp >> 32);
    KeMemoryBarrier();
    Shared->LowPart = (ULONG)Stamp;
    KeMemoryBarrier();
    Shared->High1Time = (LONG)(Stamp >> 32);
}

static
int
__cdecl
CmpSortEntries(
    _In_ const void *First,
    _In_ const void *Second)
{
    return RtlpFcCompareEntries(First, Second);
}

static
int
__cdecl
CmpSortSubscriptions(
    _In_ const void *First,
    _In_ const void *Second)
{
    return RtlpFcCompareSubscriptions(First, Second);
}

/* Configuration updates go by feature id, then by falling priority */
static
int
__cdecl
CmpSortUpdates(
    _In_ const void *First,
    _In_ const void *Second)
{
    const RTL_FEATURE_CONFIGURATION_UPDATE *Left = First;
    const RTL_FEATURE_CONFIGURATION_UPDATE *Right = Second;

    if (Left->FeatureId != Right->FeatureId)
        return (Left->FeatureId < Right->FeatureId) ? -1 : 1;

    if (Left->Priority == Right->Priority)
        return 0;

    return ((ULONG)Left->Priority > (ULONG)Right->Priority) ? -1 : 1;
}

static
int
__cdecl
CmpSortSubscriptionUpdates(
    _In_ const void *First,
    _In_ const void *Second)
{
    const RTL_FEATURE_USAGE_SUBSCRIPTION_UPDATE *Left = First;
    const RTL_FEATURE_USAGE_SUBSCRIPTION_UPDATE *Right = Second;

    return RtlpFcCompareSubscriptions(&Left->Details, &Right->Details);
}

static
LONG
CmpCompareEntryToUpdate(
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *Entry,
    _In_ const RTL_FEATURE_CONFIGURATION_UPDATE *Update)
{
    ULONG Priority = Entry->Configuration.Flags & RTL_FC_PRIORITY_MASK;

    if (Entry->Configuration.FeatureId != Update->FeatureId)
        return (Entry->Configuration.FeatureId < Update->FeatureId) ? -1 : 1;

    if (Priority == (ULONG)Update->Priority)
        return 0;

    return (Priority > (ULONG)Update->Priority) ? -1 : 1;
}

/**
 * @brief
 * Writes the parts of an update its operation names into an entry.
 */
static
VOID
CmpApplyFeatureUpdate(
    _Inout_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry,
    _In_ const RTL_FEATURE_CONFIGURATION_UPDATE *Update)
{
    ULONG Flags = Entry->Configuration.Flags;
    ULONG StoreFlags = Entry->StoreFlags;

    if (Update->Operation & FeatureConfigurationOperationFeatureState)
    {
        Flags &= ~RTL_FC_ENABLED_STATE_MASK;
        Flags |= ((ULONG)Update->EnabledState << RTL_FC_ENABLED_STATE_SHIFT) & RTL_FC_ENABLED_STATE_MASK;
    }

    if (Update->Operation & FeatureConfigurationOperationVariantState)
    {
        Flags &= ~(RTL_FC_VARIANT_MASK | RTL_FC_PAYLOAD_KIND_MASK);
        Flags |= ((ULONG)Update->Variant << RTL_FC_VARIANT_SHIFT) & RTL_FC_VARIANT_MASK;
        Flags |= ((ULONG)Update->VariantPayloadKind << RTL_FC_PAYLOAD_KIND_SHIFT) & RTL_FC_PAYLOAD_KIND_MASK;
        Entry->Configuration.VariantPayload = Update->VariantPayload;
    }

    /* The WEXP option and the store flags come along with every update */
    Flags &= ~RTL_FC_WEXP_CONFIGURATION;
    if (Update->EnabledStateOptions & 1)
        Flags |= RTL_FC_WEXP_CONFIGURATION;

    StoreFlags &= ~(RTL_FC_STORE_APPLIES_TO_BOOT | RTL_FC_STORE_GROUP_BYPASS);
    StoreFlags |= Update->Reserved[0] & (RTL_FC_STORE_APPLIES_TO_BOOT | RTL_FC_STORE_GROUP_BYPASS);

    Entry->Configuration.Flags = Flags;
    Entry->StoreFlags = StoreFlags;
}

static
BOOLEAN
CmpEntryHasState(
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *Entry)
{
    ULONG Flags = Entry->Configuration.Flags;

    if (!Entry->Configuration.FeatureId)
        return FALSE;

    return (Flags & (RTL_FC_VARIANT_MASK | RTL_FC_ENABLED_STATE_MASK |
                     RTL_FC_PAYLOAD_KIND_MASK | RTL_FC_WEXP_CONFIGURATION)) != 0;
}

static
BOOLEAN
CmpUpdateAddsState(
    _In_ const RTL_FEATURE_CONFIGURATION_UPDATE *Update)
{
    if ((Update->Operation & FeatureConfigurationOperationFeatureState) &&
        (Update->EnabledState || Update->EnabledStateOptions))
    {
        return TRUE;
    }

    if ((Update->Operation & FeatureConfigurationOperationVariantState) &&
        (Update->Variant || Update->VariantPayloadKind))
    {
        return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Walks a configuration table and a sorted update list side by side.
 *
 * @param[out] Output
 * Receives the merged entries, or NULL to only count them.
 *
 * @return
 * The number of entries the merged table holds.
 */
static
ULONG
CmpMergeFeatureTable(
    _In_opt_ const RTL_FEATURE_TABLE *Existing,
    _In_reads_(UpdateCount) const RTL_FEATURE_CONFIGURATION_UPDATE *Updates,
    _In_ ULONG UpdateCount,
    _Out_writes_opt_(return) PRTL_FEATURE_CONFIGURATION_ENTRY Output)
{
    const RTL_FEATURE_CONFIGURATION_UPDATE *Update;
    RTL_FEATURE_CONFIGURATION_ENTRY Work;
    ULONG ExistingCount = Existing ? Existing->Count : 0;
    ULONG ExistingIndex = 0;
    ULONG UpdateIndex = 0;
    ULONG Produced = 0;
    LONG Order;

    while ((ExistingIndex < ExistingCount) || (UpdateIndex < UpdateCount))
    {
        if (UpdateIndex >= UpdateCount)
            Order = -1;
        else if (ExistingIndex >= ExistingCount)
            Order = 1;
        else
            Order = CmpCompareEntryToUpdate(&Existing->Entries[ExistingIndex], &Updates[UpdateIndex]);

        if (Order < 0)
        {
            if (Output)
                Output[Produced] = Existing->Entries[ExistingIndex];
            Produced++;
            ExistingIndex++;
            continue;
        }

        Update = &Updates[UpdateIndex++];
        if (Order == 0)
        {
            Work = Existing->Entries[ExistingIndex++];

            /* A reset drops the entry altogether */
            if (Update->Operation & FeatureConfigurationOperationResetState)
                continue;
        }
        else
        {
            if (!CmpUpdateAddsState(Update))
                continue;

            RtlZeroMemory(&Work, sizeof(Work));
            Work.Configuration.FeatureId = Update->FeatureId;
            Work.Configuration.Flags = (ULONG)Update->Priority & RTL_FC_PRIORITY_MASK;
        }

        CmpApplyFeatureUpdate(&Work, Update);
        if (!CmpEntryHasState(&Work))
            continue;

        if (Output)
            Output[Produced] = Work;
        Produced++;
    }

    return Produced;
}

/**
 * @brief
 * Walks a subscription table and a sorted update list side by side.
 *
 * @param[out] Output
 * Receives the merged subscriptions, or NULL to only count them.
 */
static
ULONG
CmpMergeSubscriptionTable(
    _In_opt_ const RTL_FEATURE_SUBSCRIPTION_TABLE *Existing,
    _In_reads_(UpdateCount) const RTL_FEATURE_USAGE_SUBSCRIPTION_UPDATE *Updates,
    _In_ ULONG UpdateCount,
    _Out_writes_opt_(return) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Output)
{
    const RTL_FEATURE_USAGE_SUBSCRIPTION_UPDATE *Update;
    ULONG ExistingCount = Existing ? Existing->Count : 0;
    ULONG ExistingIndex = 0;
    ULONG UpdateIndex = 0;
    ULONG Produced = 0;
    LONG Order;

    while ((ExistingIndex < ExistingCount) || (UpdateIndex < UpdateCount))
    {
        if (UpdateIndex >= UpdateCount)
            Order = -1;
        else if (ExistingIndex >= ExistingCount)
            Order = 1;
        else
            Order = RtlpFcCompareSubscriptions(&Existing->Entries[ExistingIndex], &Updates[UpdateIndex].Details);

        if (Order < 0)
        {
            if (Output)
                Output[Produced] = Existing->Entries[ExistingIndex];
            Produced++;
            ExistingIndex++;
            continue;
        }

        Update = &Updates[UpdateIndex++];
        if (Order == 0)
        {
            /* Adding a known subscription again only refreshes its options */
            if (!Update->Remove)
            {
                if (Output)
                {
                    Output[Produced] = Existing->Entries[ExistingIndex];
                    Output[Produced].ReportingOptions = Update->Details.ReportingOptions;
                }
                Produced++;
            }
            ExistingIndex++;
            continue;
        }

        if (Update->Remove)
            continue;

        if (Output)
            Output[Produced] = Update->Details;
        Produced++;
    }

    return Produced;
}

static
NTSTATUS
CmpAllocateTable(
    _In_ ULONG Count,
    _Outptr_result_maybenull_ PVOID *Table,
    _Out_ PSIZE_T Size)
{
    ULONGLONG Bytes;
    PULONG Header;

    *Table = NULL;
    *Size = 0;
    if (!Count)
        return STATUS_SUCCESS;

    /* Both kinds of tables are a count followed by 16 byte records */
    Bytes = (ULONGLONG)Count * 16 + sizeof(ULONG);
    if (Bytes > MAXULONG)
        return STATUS_INTEGER_OVERFLOW;

    Header = ExAllocatePoolWithTag(PagedPool, (SIZE_T)Bytes, TAG_CM_FEATURE);
    if (!Header)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Header, (SIZE_T)Bytes);
    *Header = Count;
    *Table = Header;
    *Size = (SIZE_T)Bytes;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Copies a set of tables into one nonpaged block that readers share.
 */
static
NTSTATUS
CmpCreateFeatureStore(
    _In_ RTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _Out_ PCMP_FEATURE_STORE *Store)
{
    PCMP_FEATURE_STORE NewStore;
    SIZE_T Total = sizeof(*NewStore);
    PUCHAR Cursor;
    ULONG Index;
    ULONG Earlier;

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (Buffers[Index].Buffer)
            Total += ALIGN_UP_BY(Buffers[Index].Size, sizeof(ULONGLONG));
    }

    NewStore = ExAllocatePoolWithTag(NonPagedPool, Total, TAG_CM_FEATURE);
    if (!NewStore)
        return STATUS_INSUFFICIENT_RESOURCES;

    NewStore->ReferenceCount = 1;
    NewStore->ChangeStamp = ChangeStamp;
    Cursor = (PUCHAR)(NewStore + 1);

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        NewStore->Buffers[Index] = Buffers[Index];
        if (!Buffers[Index].Buffer)
            continue;

        /* Boot and runtime start out as the same table */
        for (Earlier = 0; Earlier < Index; Earlier++)
        {
            if (Buffers[Earlier].Buffer == Buffers[Index].Buffer)
                break;
        }

        if (Earlier < Index)
        {
            NewStore->Buffers[Index].Buffer = NewStore->Buffers[Earlier].Buffer;
            continue;
        }

        RtlCopyMemory(Cursor, Buffers[Index].Buffer, Buffers[Index].Size);
        NewStore->Buffers[Index].Buffer = Cursor;
        Cursor += ALIGN_UP_BY(Buffers[Index].Size, sizeof(ULONGLONG));
    }

    *Store = NewStore;
    return STATUS_SUCCESS;
}

static
VOID
CmpReleaseFeatureStore(
    _In_ PCMP_FEATURE_STORE Store)
{
    if (!InterlockedDecrement(&Store->ReferenceCount))
        ExFreePoolWithTag(Store, TAG_CM_FEATURE);
}

static
VOID
CmpInstallFeatureStore(
    _In_ PCMP_FEATURE_STORE Store)
{
    PCMP_FEATURE_STORE Previous;
    KIRQL OldIrql;

    KeAcquireSpinLock(&CmpFeatureStoreLock, &OldIrql);
    Previous = CmpFeatureStore;
    CmpFeatureStore = Store;
    KeReleaseSpinLock(&CmpFeatureStoreLock, OldIrql);

    if (Previous)
        CmpReleaseFeatureStore(Previous);
}

/**
 * @brief
 * Creates the read-only section user mode maps to see a table.
 */
static
NTSTATUS
CmpCreateFeatureSection(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ SIZE_T Size,
    _Outptr_ PVOID *SectionObject)
{
    OBJECT_ATTRIBUTES Attributes;
    LARGE_INTEGER MaximumSize;
    HANDLE Handle;
    PVOID Object = NULL;
    PVOID View = NULL;
    SIZE_T ViewSize = 0;
    NTSTATUS Status;

    *SectionObject = NULL;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, CmpFeatureSectionSd);
    MaximumSize.QuadPart = Size;
    Status = ZwCreateSection(&Handle,
                             SECTION_MAP_READ | SECTION_MAP_WRITE,
                             &Attributes,
                             &MaximumSize,
                             PAGE_READWRITE,
                             SEC_COMMIT,
                             NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(Handle,
                                       SECTION_MAP_READ | SECTION_MAP_WRITE,
                                       MmSectionObjectType,
                                       KernelMode,
                                       &Object,
                                       NULL);
    ZwClose(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = MmMapViewInSystemSpace(Object, &View, &ViewSize);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Object);
        return Status;
    }

    RtlCopyMemory(View, Data, Size);
    MmUnmapViewInSystemSpace(View);

    *SectionObject = Object;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Replaces the section of one table, dropping the old section object.
 */
static
VOID
CmpSetFeatureSection(
    _In_ SYSTEM_FEATURE_CONFIGURATION_SECTION_TYPE Type,
    _In_ RTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _In_opt_ PVOID SectionObject,
    _In_ SIZE_T Size)
{
    PVOID Previous = CmpFeatureSections[Type].SectionObject;

    CmpFeatureSections[Type].ChangeStamp = ChangeStamp;
    CmpFeatureSections[Type].SectionObject = SectionObject;
    CmpFeatureSections[Type].Size = Size;

    if (Previous)
        ObDereferenceObject(Previous);
}

static
VOID
NTAPI
CmpFeatureCallbackWorker(
    _In_ PVOID Parameter)
{
    PCMP_FEATURE_CALLBACK Registration = Parameter;

    InterlockedExchange(&Registration->Pending, 0);

    ExAcquireFastMutex(&Registration->CallLock);
    Registration->Callback(Registration->Context);
    ExReleaseFastMutex(&Registration->CallLock);

    if (!InterlockedDecrement(&Registration->References))
        KeSetEvent(&Registration->Drained, IO_NO_INCREMENT, FALSE);
}

static
VOID
CmpQueueFeatureCallback(
    _In_ PCMP_FEATURE_CALLBACK Registration)
{
    /* One pending run covers any number of changes */
    if (InterlockedCompareExchange(&Registration->Pending, 1, 0))
        return;

    InterlockedIncrement(&Registration->References);
    ExQueueWorkItem(&Registration->WorkItem, DelayedWorkQueue);
}

/**
 * @brief
 * Tells callbacks and WNF subscribers that the configuration changed.
 */
static
VOID
CmpPublishFeatureChange(
    _In_ RTL_FEATURE_CHANGE_STAMP ChangeStamp)
{
    PLIST_ENTRY Entry;
    RTL_FEATURE_CHANGE_STAMP Published;
    WNF_CHANGE_STAMP WnfStamp;
    NTSTATUS Status;
    ULONG Size;

    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&CmpFeatureCallbackLock);
    for (Entry = CmpFeatureCallbackList.Flink; Entry != &CmpFeatureCallbackList; Entry = Entry->Flink)
        CmpQueueFeatureCallback(CONTAINING_RECORD(Entry, CMP_FEATURE_CALLBACK, Link));
    ExReleasePushLockShared(&CmpFeatureCallbackLock);
    KeLeaveCriticalRegion();

    /* Never move the published stamp backwards, a later change may have won the race */
    for (;;)
    {
        Published = 0;
        WnfStamp = 0;
        Size = sizeof(Published);
        Status = ZwQueryWnfStateData(&RtlpFcChangeStateName,
                                     &RtlpFcChangeTypeId,
                                     NULL,
                                     &WnfStamp,
                                     &Published,
                                     &Size);
        if (!NT_SUCCESS(Status) || (Published >= ChangeStamp))
            break;

        Status = ZwUpdateWnfStateData(&RtlpFcChangeStateName,
                                      &ChangeStamp,
                                      sizeof(ChangeStamp),
                                      &RtlpFcChangeTypeId,
                                      NULL,
                                      WnfStamp,
                                      TRUE);
        if (Status != STATUS_UNSUCCESSFUL)
            break;
    }
}

/**
 * @brief
 * Checks that the caller may change the feature store.
 */
static
NTSTATUS
CmpCheckFeatureUpdateAccess(
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    ACCESS_MASK GrantedAccess = 0;
    NTSTATUS AccessStatus = STATUS_ACCESS_DENIED;
    BOOLEAN Granted;

    if (!CmpFeatureUpdateSd)
        return (PreviousMode == KernelMode) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;

    SeCaptureSubjectContext(&SubjectContext);
    Granted = SeAccessCheck(CmpFeatureUpdateSd,
                            &SubjectContext,
                            FALSE,
                            DesiredAccess,
                            0,
                            NULL,
                            (PGENERIC_MAPPING)&CmpFeatureUpdateMapping,
                            PreviousMode,
                            &GrantedAccess,
                            &AccessStatus);
    SeReleaseSubjectContext(&SubjectContext);

    return Granted ? STATUS_SUCCESS : AccessStatus;
}

/**
 * @brief
 * Merges configuration updates into the runtime table and publishes it.
 */
static
NTSTATUS
CmpUpdateFeatureConfigurations(
    _In_ RTL_FEATURE_CHANGE_STAMP PreviousChangeStamp,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Inout_updates_(UpdateCount) PRTL_FEATURE_CONFIGURATION_UPDATE Updates,
    _In_ ULONG UpdateCount)
{
    RTL_FEATURE_BUFFER Buffers[SystemFeatureConfigurationSectionTypeCount];
    const RTL_FEATURE_CONFIGURATION_UPDATE *Update;
    RTL_FEATURE_CHANGE_STAMP NewStamp;
    PCMP_FEATURE_STORE NewStore = NULL;
    PRTL_FEATURE_TABLE Table = NULL;
    PVOID Section = NULL;
    SIZE_T Size = 0;
    NTSTATUS Status;
    ULONG Count;
    ULONG Index;

    qsort(Updates, UpdateCount, sizeof(*Updates), CmpSortUpdates);

    for (Index = 1; Index < UpdateCount; Index++)
    {
        if ((Updates[Index].FeatureId == Updates[Index - 1].FeatureId) &&
            (Updates[Index].Priority == Updates[Index - 1].Priority))
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    for (Index = 0; Index < UpdateCount; Index++)
    {
        Update = &Updates[Index];

        /* A reset cannot be combined with anything else */
        if ((Update->Operation & FeatureConfigurationOperationResetState) &&
            (Update->Operation != FeatureConfigurationOperationResetState))
        {
            return STATUS_INVALID_PARAMETER;
        }

        if (((ULONG)Update->Priority > FeatureConfigurationPriorityMax) ||
            (CMP_FEATURE_FIXED_PRIORITIES & (1 << Update->Priority)) ||
            ((ULONG)Update->EnabledState > FeatureEnabledStateEnabled) ||
            ((ULONG)Update->EnabledStateOptions > FeatureEnabledStateOptionsWexpConfig) ||
            (Update->Variant >= (RTL_FC_VARIANT_MASK >> RTL_FC_VARIANT_SHIFT) + 1) ||
            ((ULONG)Update->VariantPayloadKind > (RTL_FC_PAYLOAD_KIND_MASK >> RTL_FC_PAYLOAD_KIND_SHIFT)))
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CmpFeatureLock);

    if (PreviousChangeStamp && (PreviousChangeStamp != CmpFeatureChangeStamp))
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    if (CmpFeatureStore)
        RtlCopyMemory(Buffers, CmpFeatureStore->Buffers, sizeof(Buffers));
    else
        RtlZeroMemory(Buffers, sizeof(Buffers));

    Count = CmpMergeFeatureTable(Buffers[ConfigurationType].Buffer, Updates, UpdateCount, NULL);
    Status = CmpAllocateTable(Count, (PVOID *)&Table, &Size);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Table)
    {
        CmpMergeFeatureTable(Buffers[ConfigurationType].Buffer, Updates, UpdateCount, Table->Entries);
        if (!NT_SUCCESS(RtlpFcValidateFeatureTable(Table, Size)))
        {
            Status = STATUS_INTERNAL_ERROR;
            goto Quit;
        }

        Status = CmpCreateFeatureSection(Table, Size, &Section);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    NewStamp = CmpNextFeatureStamp(CmpFeatureChangeStamp);
    Buffers[ConfigurationType].ChangeStamp = NewStamp;
    Buffers[ConfigurationType].Buffer = Table;
    Buffers[ConfigurationType].Size = Size;
    Buffers[SystemFeatureConfigurationSectionTypeGoverned].ChangeStamp = NewStamp;
    Buffers[SystemFeatureConfigurationSectionTypeGoverned].Buffer = NULL;
    Buffers[SystemFeatureConfigurationSectionTypeGoverned].Size = 0;

    Status = CmpCreateFeatureStore(NewStamp, Buffers, &NewStore);
    if (!NT_SUCCESS(Status))
        goto Quit;

    CmpSetFeatureSection((SYSTEM_FEATURE_CONFIGURATION_SECTION_TYPE)ConfigurationType, NewStamp, Section, Size);
    CmpSetFeatureSection(SystemFeatureConfigurationSectionTypeGoverned, NewStamp, NULL, 0);
    Section = NULL;

    CmpWriteFeatureStamp(NewStamp);
    CmpInstallFeatureStore(NewStore);

    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    if (Table)
        ExFreePoolWithTag(Table, TAG_CM_FEATURE);

    CmpPublishFeatureChange(NewStamp);
    return STATUS_SUCCESS;

Quit:
    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    if (Section)
        ObDereferenceObject(Section);
    if (Table)
        ExFreePoolWithTag(Table, TAG_CM_FEATURE);

    return Status;
}

/**
 * @brief
 * Replaces a whole configuration table with one the caller built.
 *
 * @remarks Without a buffer only the section is withdrawn; the kernel copy stays.
 */
static
NTSTATUS
CmpOverwriteFeatureConfigurations(
    _In_ RTL_FEATURE_CHANGE_STAMP PreviousChangeStamp,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _In_reads_bytes_opt_(Size) PVOID Buffer,
    _In_ SIZE_T Size)
{
    RTL_FEATURE_BUFFER Buffers[SystemFeatureConfigurationSectionTypeCount];
    RTL_FEATURE_CHANGE_STAMP NewStamp;
    PCMP_FEATURE_STORE NewStore;
    PVOID Section = NULL;
    NTSTATUS Status;

    Status = RtlpFcValidateFeatureTable(Buffer, Size);
    if (!NT_SUCCESS(Status))
        return Status;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CmpFeatureLock);

    if (PreviousChangeStamp && (PreviousChangeStamp != CmpFeatureChangeStamp))
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    NewStamp = CmpNextFeatureStamp(CmpFeatureChangeStamp);

    if (CmpFeatureStore)
        RtlCopyMemory(Buffers, CmpFeatureStore->Buffers, sizeof(Buffers));
    else
        RtlZeroMemory(Buffers, sizeof(Buffers));

    if (Buffer)
    {
        Status = CmpCreateFeatureSection(Buffer, Size, &Section);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Buffers[ConfigurationType].ChangeStamp = NewStamp;
        Buffers[ConfigurationType].Buffer = Buffer;
        Buffers[ConfigurationType].Size = Size;
    }

    Status = CmpCreateFeatureStore(NewStamp, Buffers, &NewStore);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Buffer)
        CmpSetFeatureSection((SYSTEM_FEATURE_CONFIGURATION_SECTION_TYPE)ConfigurationType, NewStamp, Section, Size);
    else
        CmpSetFeatureSection((SYSTEM_FEATURE_CONFIGURATION_SECTION_TYPE)ConfigurationType, 0, NULL, 0);
    Section = NULL;

    CmpWriteFeatureStamp(NewStamp);
    CmpInstallFeatureStore(NewStore);

    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    CmpPublishFeatureChange(NewStamp);
    return STATUS_SUCCESS;

Quit:
    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    if (Section)
        ObDereferenceObject(Section);

    return Status;
}

/**
 * @brief
 * Adds and removes usage subscriptions and publishes the new table.
 */
static
NTSTATUS
CmpUpdateFeatureSubscriptions(
    _Inout_updates_(UpdateCount) PRTL_FEATURE_USAGE_SUBSCRIPTION_UPDATE Updates,
    _In_ ULONG UpdateCount)
{
    RTL_FEATURE_BUFFER Buffers[SystemFeatureConfigurationSectionTypeCount];
    RTL_FEATURE_CHANGE_STAMP NewStamp;
    PCMP_FEATURE_STORE NewStore = NULL;
    PRTL_FEATURE_SUBSCRIPTION_TABLE Table = NULL;
    PVOID Section = NULL;
    SIZE_T Size = 0;
    NTSTATUS Status;
    ULONG Count;

    qsort(Updates, UpdateCount, sizeof(*Updates), CmpSortSubscriptionUpdates);

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CmpFeatureLock);

    if (CmpFeatureStore)
        RtlCopyMemory(Buffers, CmpFeatureStore->Buffers, sizeof(Buffers));
    else
        RtlZeroMemory(Buffers, sizeof(Buffers));

    Count = CmpMergeSubscriptionTable(Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer,
                                      Updates,
                                      UpdateCount,
                                      NULL);
    Status = CmpAllocateTable(Count, (PVOID *)&Table, &Size);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Table)
    {
        CmpMergeSubscriptionTable(Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer,
                                  Updates,
                                  UpdateCount,
                                  Table->Entries);

        /* Repeated updates leave duplicates behind, which the check rejects */
        if (!NT_SUCCESS(RtlpFcValidateSubscriptionTable(Table, Size)))
        {
            Status = STATUS_INTERNAL_ERROR;
            goto Quit;
        }

        Status = CmpCreateFeatureSection(Table, Size, &Section);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    NewStamp = CmpNextFeatureStamp(CmpFeatureChangeStamp);
    Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].ChangeStamp = NewStamp;
    Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer = Table;
    Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Size = Size;

    Status = CmpCreateFeatureStore(NewStamp, Buffers, &NewStore);
    if (!NT_SUCCESS(Status))
        goto Quit;

    CmpSetFeatureSection(SystemFeatureConfigurationSectionTypeUsageTriggers, NewStamp, Section, Size);
    Section = NULL;

    CmpWriteFeatureStamp(NewStamp);
    CmpInstallFeatureStore(NewStore);

    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    if (Table)
        ExFreePoolWithTag(Table, TAG_CM_FEATURE);

    CmpPublishFeatureChange(NewStamp);
    return STATUS_SUCCESS;

Quit:
    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    if (Section)
        ObDereferenceObject(Section);
    if (Table)
        ExFreePoolWithTag(Table, TAG_CM_FEATURE);

    return Status;
}

static
VOID
NTAPI
CmpFeatureUsageWorker(
    _In_ PVOID Parameter)
{
    RTL_FEATURE_USAGE_REPORT Reports[CMP_FEATURE_USAGE_QUEUE];
    const RTL_FEATURE_BUFFER *Buffers;
    RTL_FEATURE_CHANGE_STAMP Stamp;
    PVOID Store;
    KIRQL OldIrql;
    ULONG Count;
    ULONG Index;

    UNREFERENCED_PARAMETER(Parameter);

    KeAcquireSpinLock(&CmpFeatureUsageLock, &OldIrql);
    Count = CmpFeatureUsageCount;
    RtlCopyMemory(Reports, CmpFeatureUsageQueue, Count * sizeof(Reports[0]));
    CmpFeatureUsageCount = 0;
    CmpFeatureUsageQueued = FALSE;
    KeReleaseSpinLock(&CmpFeatureUsageLock, OldIrql);

    Store = CmReferenceFeatureStore(&Stamp, &Buffers);
    for (Index = 0; Index < Count; Index++)
    {
        RtlpFcSendUsageNotifications(&Reports[Index],
                                     Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer,
                                     Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Size);
    }
    CmDereferenceFeatureStore(Store);
}

static
BOOLEAN
CmpParseFeatureId(
    _In_ PCUNICODE_STRING Name,
    _Out_ PULONG Value)
{
    ULONG Length = Name->Length / sizeof(WCHAR);
    ULONG Result = 0;
    ULONG Next;
    ULONG Index;
    WCHAR Digit;

    if (!Name->Length || (Name->Length & 1))
        return FALSE;

    /* Leading zeros are not allowed, apart from "0" itself */
    if ((Name->Buffer[0] == L'0') && (Length > 1))
        return FALSE;

    for (Index = 0; Index < Length; Index++)
    {
        Digit = Name->Buffer[Index];
        if ((Digit < L'0') || (Digit > L'9'))
            return FALSE;

        Next = (Result * 10) + (Digit - L'0');
        if (Next < Result)
            return FALSE;

        Result = Next;
    }

    *Value = Result;
    return TRUE;
}

static
PVOID
CmpAppendFeatureRecord(
    _Inout_ PCMP_FEATURE_ARRAY Array)
{
    PUCHAR Grown;
    ULONG Capacity;

    if (Array->Count == Array->Capacity)
    {
        Capacity = Array->Capacity ? (Array->Capacity * 2) : 64;
        if (Capacity > (MAXULONG / 32))
            return NULL;

        Grown = ExAllocatePoolWithTag(PagedPool, (SIZE_T)Capacity * 16, TAG_CM_FEATURE);
        if (!Grown)
            return NULL;

        if (Array->Records)
        {
            RtlCopyMemory(Grown, Array->Records, (SIZE_T)Array->Count * 16);
            ExFreePoolWithTag(Array->Records, TAG_CM_FEATURE);
        }

        Array->Records = Grown;
        Array->Capacity = Capacity;
    }

    RtlZeroMemory(Array->Records + ((SIZE_T)Array->Count * 16), 16);
    return Array->Records + ((SIZE_T)Array->Count++ * 16);
}

static
NTSTATUS
CmpOpenFeatureKey(
    _Out_ PHANDLE Key,
    _In_opt_ HANDLE Root,
    _In_ PCUNICODE_STRING Name)
{
    OBJECT_ATTRIBUTES Attributes;

    InitializeObjectAttributes(&Attributes,
                               (PUNICODE_STRING)Name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               Root,
                               NULL);
    return ZwOpenKey(Key, KEY_READ, &Attributes);
}

static
BOOLEAN
CmpIsValueName(
    _In_ PCUNICODE_STRING Name,
    _In_ PCWSTR Expected)
{
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Expected);
    return RtlEqualUnicodeString(Name, &String, TRUE);
}

/**
 * @brief
 * Reads the configuration values of one feature override key.
 */
static
VOID
CmpReadFeatureValues(
    _In_ HANDLE Key,
    _In_ PKEY_VALUE_FULL_INFORMATION Information,
    _In_ ULONG InformationSize,
    _Inout_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry)
{
    UNICODE_STRING Name;
    ULONG ResultLength;
    ULONG Value;
    ULONG Index;
    ULONG Flags;

    for (Index = 0; ; Index++)
    {
        if (!NT_SUCCESS(ZwEnumerateValueKey(Key,
                                            Index,
                                            KeyValueFullInformation,
                                            Information,
                                            InformationSize,
                                            &ResultLength)))
        {
            break;
        }

        if ((Information->Type != REG_DWORD) || (Information->DataLength != sizeof(ULONG)))
            continue;

        Name.Buffer = Information->Name;
        Name.Length = Name.MaximumLength = (USHORT)Information->NameLength;
        Value = *(PULONG)((PUCHAR)Information + Information->DataOffset);
        Flags = Entry->Configuration.Flags;

        if (CmpIsValueName(&Name, L"EnabledState"))
        {
            if (Value <= FeatureEnabledStateEnabled)
                Flags = (Flags & ~RTL_FC_ENABLED_STATE_MASK) | (Value << RTL_FC_ENABLED_STATE_SHIFT);
        }
        else if (CmpIsValueName(&Name, L"EnabledStateOptions"))
        {
            if (Value <= FeatureEnabledStateOptionsWexpConfig)
                Flags = (Flags & ~RTL_FC_WEXP_CONFIGURATION) | (Value ? RTL_FC_WEXP_CONFIGURATION : 0);
        }
        else if (CmpIsValueName(&Name, L"Variant"))
        {
            if (Value <= (RTL_FC_VARIANT_MASK >> RTL_FC_VARIANT_SHIFT))
                Flags = (Flags & ~RTL_FC_VARIANT_MASK) | (Value << RTL_FC_VARIANT_SHIFT);
        }
        else if (CmpIsValueName(&Name, L"VariantPayloadKind"))
        {
            if (Value <= (RTL_FC_PAYLOAD_KIND_MASK >> RTL_FC_PAYLOAD_KIND_SHIFT))
                Flags = (Flags & ~RTL_FC_PAYLOAD_KIND_MASK) | (Value << RTL_FC_PAYLOAD_KIND_SHIFT);
        }
        else if (CmpIsValueName(&Name, L"GroupBypass"))
        {
            Entry->StoreFlags &= ~RTL_FC_STORE_GROUP_BYPASS;
            if (Value)
                Entry->StoreFlags |= RTL_FC_STORE_GROUP_BYPASS;
        }
        else if (CmpIsValueName(&Name, L"VariantPayload"))
        {
            Entry->Configuration.VariantPayload = Value;
        }

        Entry->Configuration.Flags = Flags;
    }
}

/**
 * @brief
 * Reads Overrides\<Priority>, one subkey per feature.
 */
static
VOID
CmpLoadPriorityOverrides(
    _In_ HANDLE OverridesKey,
    _In_ ULONG Priority,
    _Inout_ PCMP_FEATURE_ARRAY Array,
    _In_ PVOID Scratch,
    _In_ ULONG ScratchSize)
{
    PKEY_BASIC_INFORMATION Basic = Scratch;
    PRTL_FEATURE_CONFIGURATION_ENTRY Entry;
    UNICODE_STRING Name;
    WCHAR NameBuffer[12];
    HANDLE PriorityKey;
    HANDLE FeatureKey;
    ULONG ResultLength;
    ULONG RegistryId;
    ULONG Index;
    NTSTATUS Status;

    RtlInitEmptyUnicodeString(&Name, NameBuffer, sizeof(NameBuffer));
    if (!NT_SUCCESS(RtlIntegerToUnicodeString(Priority, 10, &Name)))
        return;

    if (!NT_SUCCESS(CmpOpenFeatureKey(&PriorityKey, OverridesKey, &Name)))
        return;

    for (Index = 0; ; Index++)
    {
        Status = ZwEnumerateKey(PriorityKey, Index, KeyBasicInformation, Basic, ScratchSize / 2, &ResultLength);
        if (!NT_SUCCESS(Status))
            break;

        Name.Buffer = Basic->Name;
        Name.Length = Name.MaximumLength = (USHORT)Basic->NameLength;
        if (!CmpParseFeatureId(&Name, &RegistryId))
            continue;

        Status = CmpOpenFeatureKey(&FeatureKey, PriorityKey, &Name);
        if ((Status == STATUS_OBJECT_NAME_NOT_FOUND) || (Status == STATUS_OBJECT_PATH_NOT_FOUND))
            continue;
        if (!NT_SUCCESS(Status))
            break;

        Entry = CmpAppendFeatureRecord(Array);
        if (Entry)
        {
            Entry->Configuration.FeatureId = RtlpFcDecodeRegistryFeatureId(RegistryId);
            Entry->Configuration.Flags = Priority & RTL_FC_PRIORITY_MASK;
            CmpReadFeatureValues(FeatureKey,
                                 (PKEY_VALUE_FULL_INFORMATION)((PUCHAR)Scratch + (ScratchSize / 2)),
                                 ScratchSize / 2,
                                 Entry);
        }

        ZwClose(FeatureKey);
        if (!Entry)
            break;
    }

    ZwClose(PriorityKey);
}

/**
 * @brief
 * Reads the group policy overrides, which all have the user policy priority.
 */
static
VOID
CmpLoadPolicyOverrides(
    _Inout_ PCMP_FEATURE_ARRAY Array,
    _In_ PVOID Scratch,
    _In_ ULONG ScratchSize)
{
    PKEY_VALUE_FULL_INFORMATION Information = Scratch;
    PRTL_FEATURE_CONFIGURATION_ENTRY Entry;
    UNICODE_STRING Name;
    HANDLE Key;
    ULONG ResultLength;
    ULONG RegistryId;
    ULONG Value;
    ULONG Index;

    RtlInitUnicodeString(&Name,
                         L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Policies\\Microsoft\\FeatureManagement\\Overrides");
    if (!NT_SUCCESS(CmpOpenFeatureKey(&Key, NULL, &Name)))
        return;

    for (Index = 0; ; Index++)
    {
        if (!NT_SUCCESS(ZwEnumerateValueKey(Key,
                                            Index,
                                            KeyValueFullInformation,
                                            Information,
                                            ScratchSize,
                                            &ResultLength)))
        {
            break;
        }

        Name.Buffer = Information->Name;
        Name.Length = Name.MaximumLength = (USHORT)Information->NameLength;
        if (!CmpParseFeatureId(&Name, &RegistryId) ||
            (Information->Type != REG_DWORD) ||
            (Information->DataLength != sizeof(ULONG)))
        {
            continue;
        }

        Value = *(PULONG)((PUCHAR)Information + Information->DataOffset);
        Entry = CmpAppendFeatureRecord(Array);
        if (!Entry)
            break;

        Entry->Configuration.FeatureId = RtlpFcDecodeRegistryFeatureId(RegistryId);
        Entry->Configuration.Flags = FeatureConfigurationPriorityUserPolicy |
            ((Value ? FeatureEnabledStateEnabled : FeatureEnabledStateDisabled) << RTL_FC_ENABLED_STATE_SHIFT);
    }

    ZwClose(Key);
}

/* Overrides some servicing paths left behind and Windows ignores */
static
BOOLEAN
CmpIsIgnoredOverride(
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *Entry)
{
    ULONG Priority = Entry->Configuration.Flags & RTL_FC_PRIORITY_MASK;
    ULONG State = (Entry->Configuration.Flags & RTL_FC_ENABLED_STATE_MASK) >> RTL_FC_ENABLED_STATE_SHIFT;
    BOOLEAN Matches;

    if (((Priority == FeatureConfigurationPriorityService) || (Priority == FeatureConfigurationPriorityUser)) &&
        (State == FeatureEnabledStateDefault))
    {
        return TRUE;
    }

    if (State == FeatureEnabledStateDefault)
        Matches = (Priority == FeatureConfigurationPriorityReserved5);
    else if (State == FeatureEnabledStateEnabled)
        Matches = (Priority == FeatureConfigurationPriorityUser) || (Priority == FeatureConfigurationPriorityTest);
    else
        Matches = FALSE;

    return Matches && ((Entry->Configuration.FeatureId == 57341504) ||
                       (Entry->Configuration.FeatureId == 58144892));
}

/**
 * @brief
 * Drops repeated feature and priority pairs, keeping the last one, and
 * overrides that are ignored. A single entry is left alone.
 */
static
VOID
CmpSanitizeOverrides(
    _Inout_ PCMP_FEATURE_ARRAY Array)
{
    PRTL_FEATURE_CONFIGURATION_ENTRY Entries = (PRTL_FEATURE_CONFIGURATION_ENTRY)Array->Records;
    ULONG Kept = 0;
    ULONG Index;

    if (Array->Count <= 1)
        return;

    for (Index = 0; Index < Array->Count; Index++)
    {
        if ((Index + 1 < Array->Count) && !RtlpFcCompareEntries(&Entries[Index], &Entries[Index + 1]))
            continue;

        if (CmpIsIgnoredOverride(&Entries[Index]))
            continue;

        Entries[Kept++] = Entries[Index];
    }

    Array->Count = Kept;
}

/**
 * @brief
 * Reads UsageSubscriptions\<feature>\<subscription> keys.
 */
static
VOID
CmpLoadFeatureSubscriptions(
    _Inout_ PCMP_FEATURE_ARRAY Array,
    _In_ PVOID Scratch,
    _In_ ULONG ScratchSize)
{
    PKEY_BASIC_INFORMATION Basic = Scratch;
    PKEY_VALUE_FULL_INFORMATION Information = (PKEY_VALUE_FULL_INFORMATION)((PUCHAR)Scratch + (ScratchSize / 2));
    PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Subscription;
    UNICODE_STRING Name;
    HANDLE Root;
    HANDLE FeatureKey;
    HANDLE SubscriptionKey;
    ULONG ResultLength;
    ULONG RegistryId;
    ULONG FeatureIndex;
    ULONG Index;
    ULONG ValueIndex;
    ULONG Value;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name,
                         L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FeatureManagement\\UsageSubscriptions");
    if (!NT_SUCCESS(CmpOpenFeatureKey(&Root, NULL, &Name)))
        return;

    for (FeatureIndex = 0; ; FeatureIndex++)
    {
        if (!NT_SUCCESS(ZwEnumerateKey(Root, FeatureIndex, KeyBasicInformation, Basic, ScratchSize / 2, &ResultLength)))
            break;

        Name.Buffer = Basic->Name;
        Name.Length = Name.MaximumLength = (USHORT)Basic->NameLength;
        if (!CmpParseFeatureId(&Name, &RegistryId))
            continue;

        if (!NT_SUCCESS(CmpOpenFeatureKey(&FeatureKey, Root, &Name)))
            continue;

        for (Index = 0; ; Index++)
        {
            if (!NT_SUCCESS(ZwEnumerateKey(FeatureKey, Index, KeyBasicInformation, Basic, ScratchSize / 2, &ResultLength)))
                break;

            Name.Buffer = Basic->Name;
            Name.Length = Name.MaximumLength = (USHORT)Basic->NameLength;
            Status = CmpOpenFeatureKey(&SubscriptionKey, FeatureKey, &Name);
            if (!NT_SUCCESS(Status))
                continue;

            Subscription = CmpAppendFeatureRecord(Array);
            if (Subscription)
            {
                Subscription->FeatureId = RtlpFcDecodeRegistryFeatureId(RegistryId);

                for (ValueIndex = 0; ; ValueIndex++)
                {
                    if (!NT_SUCCESS(ZwEnumerateValueKey(SubscriptionKey,
                                                        ValueIndex,
                                                        KeyValueFullInformation,
                                                        Information,
                                                        ScratchSize / 2,
                                                        &ResultLength)))
                    {
                        break;
                    }

                    Name.Buffer = Information->Name;
                    Name.Length = Name.MaximumLength = (USHORT)Information->NameLength;

                    if ((Information->Type == REG_BINARY) &&
                        (Information->DataLength == sizeof(Subscription->ReportingTarget)) &&
                        CmpIsValueName(&Name, L"ReportingTarget"))
                    {
                        RtlCopyMemory(&Subscription->ReportingTarget,
                                      (PUCHAR)Information + Information->DataOffset,
                                      sizeof(Subscription->ReportingTarget));
                        continue;
                    }

                    if ((Information->Type != REG_DWORD) || (Information->DataLength != sizeof(ULONG)))
                        continue;

                    Value = *(PULONG)((PUCHAR)Information + Information->DataOffset);
                    if (Value > MAXUSHORT)
                        continue;

                    if (CmpIsValueName(&Name, L"ReportingKind"))
                    {
                        Subscription->ReportingKind = (USHORT)Value;
                    }
                    else if (CmpIsValueName(&Name, L"ReportingOptions"))
                    {
                        Subscription->ReportingOptions = (USHORT)Value;
                    }
                }
            }

            ZwClose(SubscriptionKey);
            if (!Subscription)
                break;
        }

        ZwClose(FeatureKey);
    }

    ZwClose(Root);
}

/**
 * @brief
 * Turns a list of records into a table, sorting it and keeping the last of
 * any records that compare equal.
 */
static
VOID
CmpBuildTableFromArray(
    _Inout_ PCMP_FEATURE_ARRAY Array,
    _In_ BOOLEAN Subscriptions,
    _Outptr_result_maybenull_ PVOID *Table,
    _Out_ PSIZE_T Size)
{
    PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Details;
    ULONG Kept = 0;
    ULONG Index;
    PULONG Header;

    *Table = NULL;
    *Size = 0;

    if (Subscriptions)
    {
        qsort(Array->Records, Array->Count, 16, CmpSortSubscriptions);

        Details = (PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS)Array->Records;
        for (Index = 0; Index < Array->Count; Index++)
        {
            if ((Index + 1 < Array->Count) && !RtlpFcCompareSubscriptions(&Details[Index], &Details[Index + 1]))
                continue;

            Details[Kept++] = Details[Index];
        }
        Array->Count = Kept;
    }
    else
    {
        qsort(Array->Records, Array->Count, 16, CmpSortEntries);
        CmpSanitizeOverrides(Array);
    }

    if (!NT_SUCCESS(CmpAllocateTable(Array->Count, (PVOID *)&Header, Size)) || !Header)
        return;

    RtlCopyMemory(Header + 1, Array->Records, (SIZE_T)Array->Count * 16);
    *Table = Header;
}

static
PSECURITY_DESCRIPTOR
CmpBuildFeatureSd(
    _In_ PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    UNICODE_STRING String;
    NTSTATUS Status;

    RtlInitUnicodeString(&String, Sddl);
    Status = SepConvertSddlToSecurityDescriptor(&String, &Descriptor);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Feature store descriptor failed: 0x%lx\n", Status);
        return NULL;
    }

    return Descriptor;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Builds the boot feature configuration from the registry and publishes it.
 */
VOID
NTAPI
CmInitializeFeatureConfiguration(VOID)
{
    RTL_FEATURE_BUFFER Buffers[SystemFeatureConfigurationSectionTypeCount];
    CMP_FEATURE_ARRAY Array = {0};
    PCMP_FEATURE_STORE Store = NULL;
    RTL_FEATURE_CHANGE_STAMP Stamp;
    PVOID Overrides = NULL;
    PVOID Subscriptions = NULL;
    PVOID BootSection = NULL;
    PVOID UsageSection = NULL;
    SIZE_T OverridesSize = 0;
    SIZE_T SubscriptionsSize = 0;
    UNICODE_STRING Name;
    HANDLE Key;
    PVOID Scratch;
    ULONG Priority;
    BOOLEAN Queue;
    KIRQL OldIrql;

    PAGED_CODE();

    ExInitializeWorkItem(&CmpFeatureUsageWorkItem, CmpFeatureUsageWorker, NULL);

    CmpFeatureSectionSd = CmpBuildFeatureSd(CmpFeatureSectionSddl);
    CmpFeatureUpdateSd = CmpBuildFeatureSd(CmpFeatureUpdateSddl);

    Scratch = ExAllocatePoolWithTag(PagedPool, PAGE_SIZE, TAG_CM_FEATURE);
    if (Scratch)
    {
        RtlInitUnicodeString(&Name,
                             L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FeatureManagement\\Overrides");
        if (NT_SUCCESS(CmpOpenFeatureKey(&Key, NULL, &Name)))
        {
            for (Priority = 0; Priority <= FeatureConfigurationPriorityMax; Priority++)
            {
                if (Priority != FeatureConfigurationPriorityUserPolicy)
                    CmpLoadPriorityOverrides(Key, Priority, &Array, Scratch, PAGE_SIZE);
                else
                    CmpLoadPolicyOverrides(&Array, Scratch, PAGE_SIZE);
            }
            ZwClose(Key);
        }
        else
        {
            CmpLoadPolicyOverrides(&Array, Scratch, PAGE_SIZE);
        }

        CmpBuildTableFromArray(&Array, FALSE, &Overrides, &OverridesSize);
        Array.Count = 0;

        CmpLoadFeatureSubscriptions(&Array, Scratch, PAGE_SIZE);
        CmpBuildTableFromArray(&Array, TRUE, &Subscriptions, &SubscriptionsSize);

        ExFreePoolWithTag(Scratch, TAG_CM_FEATURE);
    }

    if (Array.Records)
        ExFreePoolWithTag(Array.Records, TAG_CM_FEATURE);

    if (Overrides && !NT_SUCCESS(CmpCreateFeatureSection(Overrides, OverridesSize, &BootSection)))
        DPRINT1("No section for the boot feature table\n");

    if (Subscriptions && !NT_SUCCESS(CmpCreateFeatureSection(Subscriptions, SubscriptionsSize, &UsageSection)))
        DPRINT1("No section for the usage subscription table\n");

    Stamp = CmpNextFeatureStamp(0);
    RtlZeroMemory(Buffers, sizeof(Buffers));
    Buffers[SystemFeatureConfigurationSectionTypeBoot].ChangeStamp = Stamp;
    Buffers[SystemFeatureConfigurationSectionTypeBoot].Buffer = Overrides;
    Buffers[SystemFeatureConfigurationSectionTypeBoot].Size = OverridesSize;
    Buffers[SystemFeatureConfigurationSectionTypeRuntime] = Buffers[SystemFeatureConfigurationSectionTypeBoot];
    Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].ChangeStamp = Stamp;
    Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer = Subscriptions;
    Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Size = SubscriptionsSize;
    Buffers[SystemFeatureConfigurationSectionTypeGoverned].ChangeStamp = Stamp;

    if (!NT_SUCCESS(CmpCreateFeatureStore(Stamp, Buffers, &Store)))
        Store = NULL;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CmpFeatureLock);

    /* Runtime starts out sharing the boot section */
    if (BootSection)
        ObReferenceObject(BootSection);
    CmpSetFeatureSection(SystemFeatureConfigurationSectionTypeBoot, Stamp, BootSection, OverridesSize);
    CmpSetFeatureSection(SystemFeatureConfigurationSectionTypeRuntime, Stamp, BootSection, OverridesSize);
    CmpSetFeatureSection(SystemFeatureConfigurationSectionTypeUsageTriggers, Stamp, UsageSection, SubscriptionsSize);
    CmpSetFeatureSection(SystemFeatureConfigurationSectionTypeGoverned, Stamp, NULL, 0);

    CmpWriteFeatureStamp(Stamp);
    if (Store)
        CmpInstallFeatureStore(Store);

    ExReleasePushLockExclusive(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    if (Overrides)
        ExFreePoolWithTag(Overrides, TAG_CM_FEATURE);
    if (Subscriptions)
        ExFreePoolWithTag(Subscriptions, TAG_CM_FEATURE);

    /* Reports made during boot have been waiting for the subscription table */
    KeAcquireSpinLock(&CmpFeatureUsageLock, &OldIrql);
    CmpFeatureUsageReady = TRUE;
    Queue = (CmpFeatureUsageCount != 0) && !CmpFeatureUsageQueued;
    if (Queue)
        CmpFeatureUsageQueued = TRUE;
    KeReleaseSpinLock(&CmpFeatureUsageLock, OldIrql);

    if (Queue)
        ExQueueWorkItem(&CmpFeatureUsageWorkItem, DelayedWorkQueue);

    CmpPublishFeatureChange(Stamp);
}

/**
 * @brief
 * Takes a reference on the current tables.
 *
 * @param[out] Buffers
 * Receives the tables, which stay valid until CmDereferenceFeatureStore.
 *
 * @return
 * A reference to pass to CmDereferenceFeatureStore, or NULL before boot
 * configuration is loaded.
 */
PVOID
NTAPI
CmReferenceFeatureStore(
    _Out_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ const struct _RTL_FEATURE_BUFFER **Buffers)
{
    PCMP_FEATURE_STORE Store;
    KIRQL OldIrql;

    KeAcquireSpinLock(&CmpFeatureStoreLock, &OldIrql);
    Store = CmpFeatureStore;
    if (Store)
        InterlockedIncrement(&Store->ReferenceCount);
    KeReleaseSpinLock(&CmpFeatureStoreLock, OldIrql);

    if (!Store)
    {
        *ChangeStamp = 0;
        *Buffers = CmpFeatureEmptyBuffers;
        return NULL;
    }

    *ChangeStamp = Store->ChangeStamp;
    *Buffers = Store->Buffers;
    return Store;
}

VOID
NTAPI
CmDereferenceFeatureStore(
    _In_opt_ PVOID Store)
{
    if (Store)
        CmpReleaseFeatureStore(Store);
}

/**
 * @brief
 * Returns the stamp of the last feature store change.
 */
RTL_FEATURE_CHANGE_STAMP
NTAPI
CmQueryFeatureChangeStamp(VOID)
{
    volatile KSYSTEM_TIME *Shared = &SharedUserData->FeatureConfigurationChangeStamp;
    ULONG Low;
    LONG High;

    do
    {
        High = Shared->High1Time;
        Low = Shared->LowPart;
    } while (High != Shared->High2Time);

    return ((ULONGLONG)(ULONG)High << 32) | Low;
}

/**
 * @brief
 * Handles NtSetSystemInformation(SystemFeatureConfigurationInformation).
 */
NTSTATUS
NTAPI
CmUpdateFeatureConfiguration(
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PSYSTEM_FEATURE_CONFIGURATION_UPDATE Request = NULL;
    PVOID Table = NULL;
    SIZE_T TableSize;
    ULONGLONG Needed;
    NTSTATUS Status;

    Status = CmpCheckFeatureUpdateAccess(CMP_FEATURE_UPDATE_CONFIGURATION, PreviousMode);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Length < sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;

    Request = ExAllocatePoolWithTag(PagedPool, Length, TAG_CM_FEATURE);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        RtlCopyMemory(Request, Buffer, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Request->UpdateType == SystemFeatureConfigurationUpdateTypeUpdate)
    {
        Needed = (ULONGLONG)Request->UpdateCount * sizeof(Request->Updates[0]);
        if ((Needed > MAXULONG) || (Needed + FIELD_OFFSET(SYSTEM_FEATURE_CONFIGURATION_UPDATE, Updates) > MAXULONG))
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else if (Needed + FIELD_OFFSET(SYSTEM_FEATURE_CONFIGURATION_UPDATE, Updates) != Length)
        {
            Status = STATUS_INFO_LENGTH_MISMATCH;
        }
        else if (Request->ConfigurationType != RtlFeatureConfigurationRuntime)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else
        {
            Status = CmpUpdateFeatureConfigurations(Request->PreviousChangeStamp,
                                                    Request->ConfigurationType,
                                                    Request->Updates,
                                                    Request->UpdateCount);
        }
    }
    else if (Request->UpdateType == SystemFeatureConfigurationUpdateTypeOverwrite)
    {
        if (Length != RTL_FC_OVERWRITE_REQUEST_SIZE)
        {
            Status = STATUS_INFO_LENGTH_MISMATCH;
            goto Quit;
        }

        if (Request->ConfigurationType != RtlFeatureConfigurationRuntime)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }

        /* An empty buffer is taken as no buffer at all */
        TableSize = Request->Overwrite.BufferSize;
        if (TableSize)
        {
            Table = ExAllocatePoolWithTag(PagedPool, TableSize, TAG_CM_FEATURE);
            if (!Table)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto Quit;
            }

            _SEH2_TRY
            {
                if (PreviousMode != KernelMode)
                    ProbeForRead(Request->Overwrite.Buffer, TableSize, sizeof(ULONG));

                RtlCopyMemory(Table, Request->Overwrite.Buffer, TableSize);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            if (!NT_SUCCESS(Status))
                goto Quit;
        }

        Status = CmpOverwriteFeatureConfigurations(Request->PreviousChangeStamp,
                                                   Request->ConfigurationType,
                                                   Table,
                                                   TableSize);
    }
    else
    {
        Status = STATUS_INVALID_PARAMETER;
    }

Quit:
    if (Table)
        ExFreePoolWithTag(Table, TAG_CM_FEATURE);
    ExFreePoolWithTag(Request, TAG_CM_FEATURE);
    return Status;
}

/**
 * @brief
 * Handles NtSetSystemInformation(SystemFeatureUsageSubscriptionInformation).
 */
NTSTATUS
NTAPI
CmUpdateFeatureUsageSubscription(
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PSYSTEM_FEATURE_USAGE_SUBSCRIPTION_UPDATE Request;
    ULONGLONG Needed;
    NTSTATUS Status;

    Status = CmpCheckFeatureUpdateAccess(CMP_FEATURE_UPDATE_SUBSCRIPTIONS, PreviousMode);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Length < sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;

    Request = ExAllocatePoolWithTag(PagedPool, Length, TAG_CM_FEATURE);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        RtlCopyMemory(Request, Buffer, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
    {
        Needed = (ULONGLONG)Request->SubscriptionCount * sizeof(Request->Subscriptions[0]);
        if ((Needed > MAXULONG) || (Needed + FIELD_OFFSET(SYSTEM_FEATURE_USAGE_SUBSCRIPTION_UPDATE, Subscriptions) > MAXULONG))
            Status = STATUS_INVALID_PARAMETER;
        else if (Needed + FIELD_OFFSET(SYSTEM_FEATURE_USAGE_SUBSCRIPTION_UPDATE, Subscriptions) != Length)
            Status = STATUS_INFO_LENGTH_MISMATCH;
        else
            Status = CmpUpdateFeatureSubscriptions(Request->Subscriptions, Request->SubscriptionCount);
    }

    ExFreePoolWithTag(Request, TAG_CM_FEATURE);
    return Status;
}

/**
 * @brief
 * Hands out handles to the sections that changed since the caller last looked.
 *
 * @remarks Types the caller is up to date on come back as all zero.
 */
NTSTATUS
NTAPI
CmQueryFeatureConfigurationSections(
    _In_ PSYSTEM_FEATURE_CONFIGURATION_SECTIONS_REQUEST Request,
    _Out_ PSYSTEM_FEATURE_CONFIGURATION_SECTIONS_INFORMATION Information,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    CMP_FEATURE_SECTION Sections[SystemFeatureConfigurationSectionTypeCount];
    HANDLE Handles[SystemFeatureConfigurationSectionTypeCount] = {0};
    RTL_FEATURE_CHANGE_STAMP Overall;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    RtlZeroMemory(Sections, sizeof(Sections));
    RtlZeroMemory(Information, sizeof(*Information));

    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&CmpFeatureLock);

    Overall = CmpFeatureChangeStamp;
    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (Request->PreviousChangeStamps[Index] >= CmpFeatureSections[Index].ChangeStamp)
            continue;

        Sections[Index] = CmpFeatureSections[Index];
        if (Sections[Index].SectionObject)
            ObReferenceObject(Sections[Index].SectionObject);
    }

    ExReleasePushLockShared(&CmpFeatureLock);
    KeLeaveCriticalRegion();

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (!Sections[Index].SectionObject)
            continue;

        Status = ObOpenObjectByPointer(Sections[Index].SectionObject,
                                       (PreviousMode == KernelMode) ? OBJ_KERNEL_HANDLE : 0,
                                       NULL,
                                       SECTION_MAP_READ,
                                       MmSectionObjectType,
                                       PreviousMode,
                                       &Handles[Index]);
        if (!NT_SUCCESS(Status))
            break;
    }

    if (NT_SUCCESS(Status))
    {
        Information->OverallChangeStamp = Overall;
        for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
        {
            Information->Descriptors[Index].ChangeStamp = Sections[Index].ChangeStamp;
            Information->Descriptors[Index].Section = Handles[Index];
            Information->Descriptors[Index].Size = Sections[Index].Size;
            Handles[Index] = NULL;
        }
    }

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (Handles[Index])
            ObCloseHandle(Handles[Index], PreviousMode);
        if (Sections[Index].SectionObject)
            ObDereferenceObject(Sections[Index].SectionObject);
    }

    return Status;
}

/**
 * @brief
 * Handles NtQuerySystemInformationEx(SystemFeatureConfigurationInformation).
 *
 * @return
 * For STATUS_NOT_FOUND and STATUS_NO_DATA_DETECTED, Information carries only the stamp.
 */
NTSTATUS
NTAPI
CmQuerySingleFeatureConfiguration(
    _In_ PSYSTEM_FEATURE_CONFIGURATION_QUERY Query,
    _Out_ PSYSTEM_FEATURE_CONFIGURATION_INFORMATION Information)
{
    RTL_FEATURE_CONFIGURATION Configuration;
    RTL_FEATURE_CHANGE_STAMP Stamp = 0;
    NTSTATUS Status;

    RtlZeroMemory(Information, sizeof(*Information));
    RtlZeroMemory(&Configuration, sizeof(Configuration));

    Status = RtlQueryFeatureConfiguration(Query->FeatureId, Query->ConfigurationType, &Stamp, &Configuration);
    if (NT_SUCCESS(Status))
    {
        Information->ChangeStamp = Stamp;
        Information->Configuration = Configuration;
        return STATUS_SUCCESS;
    }

    if ((Status == STATUS_NOT_FOUND) || (Status == STATUS_NO_DATA_DETECTED))
        Information->ChangeStamp = Stamp;

    return Status;
}

/**
 * @brief
 * Queues a usage report for delivery to its subscribers.
 *
 * @return
 * STATUS_INSUFFICIENT_RESOURCES when the queue is full.
 */
NTSTATUS
NTAPI
CmNotifyFeatureUsage(
    _In_ const RTL_FEATURE_USAGE_REPORT *Report)
{
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Queue = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&CmpFeatureUsageLock, &OldIrql);
    if (CmpFeatureUsageCount >= CMP_FEATURE_USAGE_QUEUE)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        CmpFeatureUsageQueue[CmpFeatureUsageCount++] = *Report;
        if (CmpFeatureUsageReady && !CmpFeatureUsageQueued)
        {
            CmpFeatureUsageQueued = TRUE;
            Queue = TRUE;
        }
    }
    KeReleaseSpinLock(&CmpFeatureUsageLock, OldIrql);

    if (Queue)
        ExQueueWorkItem(&CmpFeatureUsageWorkItem, DelayedWorkQueue);

    return Status;
}

/**
 * @brief
 * Registers a callback that runs on a worker thread after each change.
 *
 * @param[in] ChangeStamp
 * The stamp the caller last saw. The callback runs right away when it is stale.
 */
NTSTATUS
NTAPI
CmRegisterFeatureChangeCallback(
    _In_ PRTL_FEATURE_CONFIGURATION_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PVOID *Handle)
{
    PCMP_FEATURE_CALLBACK Registration;

    Registration = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Registration), TAG_CM_FEATURE);
    if (!Registration)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Registration, sizeof(*Registration));
    Registration->Callback = Callback;
    Registration->Context = Context;
    Registration->References = 1;
    ExInitializeFastMutex(&Registration->CallLock);
    KeInitializeEvent(&Registration->Drained, NotificationEvent, FALSE);
    ExInitializeWorkItem(&Registration->WorkItem, CmpFeatureCallbackWorker, Registration);

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CmpFeatureCallbackLock);
    InsertTailList(&CmpFeatureCallbackList, &Registration->Link);
    if (ChangeStamp && (*ChangeStamp != CmQueryFeatureChangeStamp()))
        CmpQueueFeatureCallback(Registration);
    ExReleasePushLockExclusive(&CmpFeatureCallbackLock);
    KeLeaveCriticalRegion();

    *Handle = Registration;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Removes a change callback, waiting for a run in progress to finish.
 */
VOID
NTAPI
CmUnregisterFeatureChangeCallback(
    _In_ PVOID Handle)
{
    PCMP_FEATURE_CALLBACK Registration = Handle;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&CmpFeatureCallbackLock);
    RemoveEntryList(&Registration->Link);
    ExReleasePushLockExclusive(&CmpFeatureCallbackLock);
    KeLeaveCriticalRegion();

    if (InterlockedDecrement(&Registration->References))
        KeWaitForSingleObject(&Registration->Drained, Executive, KernelMode, FALSE, NULL);

    ExFreePoolWithTag(Registration, TAG_CM_FEATURE);
}

/* EOF */
