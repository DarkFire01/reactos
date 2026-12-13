/*
 * PROJECT:     ReactOS Runtime Library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Feature configuration table lookups shared by ntdll and the kernel
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <rtl.h>
#include <featcfg.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

#define TAG_FEATURE_USAGE   'uFtR'

C_ASSERT(sizeof(RTL_FEATURE_CONFIGURATION_ENTRY) == 16);
C_ASSERT(sizeof(RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS) == 16);
C_ASSERT(sizeof(RTL_FEATURE_USAGE_RECORD) == 8);

/* Published with the overall change stamp whenever any table changes */
const WNF_STATE_NAME RtlpFcChangeStateName = {{0xA3BC0875, 0x0280032E}};

const GUID RtlpFcChangeTypeId =
    {0x48F96463, 0x52D6, 0x4E85, {0x9C, 0x02, 0xF2, 0xC1, 0x4E, 0x17, 0x26, 0x4E}};

/* User mode only declares the Nt WNF calls; kernel callers need previous mode KernelMode */
#ifdef NTOS_MODE_USER
#define RtlpFcQueryStateData    NtQueryWnfStateData
#define RtlpFcUpdateStateData   NtUpdateWnfStateData
#else
#define RtlpFcQueryStateData    ZwQueryWnfStateData
#define RtlpFcUpdateStateData   ZwUpdateWnfStateData
#endif

/* PRIVATE FUNCTIONS **********************************************************/

/**
 * @brief
 * Finds the first record of a feature in a table of 16 byte records sorted by
 * feature id. Configuration entries put higher priorities first, so this is
 * also the one that wins.
 */
static
PVOID
RtlpFcFindFirstRecord(
    _In_reads_bytes_(Count * 16) const VOID *Records,
    _In_ ULONG Count,
    _In_ RTL_FEATURE_ID FeatureId)
{
    const UCHAR *Base = Records;
    const RTL_FEATURE_ID *Record;
    ULONG Low = 0;
    ULONG High = Count;
    ULONG Middle;

    while (Low < High)
    {
        Middle = Low + ((High - Low) / 2);
        Record = (const RTL_FEATURE_ID *)(Base + ((SIZE_T)Middle * 16));
        if (*Record < FeatureId)
            Low = Middle + 1;
        else
            High = Middle;
    }

    if (Low >= Count)
        return NULL;

    Record = (const RTL_FEATURE_ID *)(Base + ((SIZE_T)Low * 16));
    return (*Record == FeatureId) ? (PVOID)Record : NULL;
}

/**
 * @brief
 * Marks whether a feature has usage subscriptions. A subscription that asks for
 * WEXP reporting also flags the configuration as a WEXP one.
 */
static
VOID
RtlpFcApplySubscriptions(
    _In_ const RTL_FEATURE_BUFFER *UsageBuffer,
    _Inout_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry)
{
    const RTL_FEATURE_SUBSCRIPTION_TABLE *Table = UsageBuffer->Buffer;
    const RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS *Match = NULL;
    ULONG Flags = Entry->Configuration.Flags;

    if (Table && Table->Count)
        Match = RtlpFcFindFirstRecord(Table->Entries, Table->Count, Entry->Configuration.FeatureId);

    if (!Match)
    {
        Entry->Configuration.Flags = Flags & ~RTL_FC_HAS_SUBSCRIPTIONS;
        return;
    }

    Flags |= RTL_FC_HAS_SUBSCRIPTIONS;
    if (!(Flags & RTL_FC_WEXP_CONFIGURATION) && (Match->ReportingOptions & 1))
        Flags |= RTL_FC_WEXP_CONFIGURATION;

    Entry->Configuration.Flags = Flags;
}

/**
 * @brief
 * Adds one report to the state data of a usage target, unless it is already there.
 */
static
NTSTATUS
RtlpFcNotifyUsageTarget(
    _In_ const RTL_FEATURE_USAGE_REPORT *Report,
    _In_ const RTL_FEATURE_USAGE_SUBSCRIPTION_TARGET *Target)
{
    PRTL_FEATURE_USAGE_RECORD Records;
    WNF_CHANGE_STAMP Stamp;
    NTSTATUS Status;
    ULONG Size;
    ULONG Count;
    ULONG Index;

    Records = RtlpAllocateMemory(RTL_FC_USAGE_TARGET_SIZE, TAG_FEATURE_USAGE);
    if (!Records)
        return STATUS_NO_MEMORY;

    for (;;)
    {
        Size = RTL_FC_USAGE_TARGET_SIZE;
        Stamp = 0;
        Status = RtlpFcQueryStateData((PCWNF_STATE_NAME)Target, NULL, NULL, &Stamp, Records, &Size);
        if (!NT_SUCCESS(Status))
            break;

        /* Anything that is not a whole list of records is thrown away */
        if (Size % sizeof(*Records))
            Size = 0;

        Count = Size / sizeof(*Records);
        for (Index = 0; Index < Count; Index++)
        {
            if ((Records[Index].FeatureId == Report->FeatureId) &&
                (Records[Index].ReportingKind == Report->ReportingKind))
            {
                break;
            }
        }

        if ((Index < Count) || (Count >= (RTL_FC_USAGE_TARGET_SIZE / sizeof(*Records))))
            break;

        Records[Count].FeatureId = Report->FeatureId;
        Records[Count].ReportingKind = Report->ReportingKind;
        Records[Count].Reserved = 0;

        /* Another writer got in first when the stamp no longer matches, so start over */
        Status = RtlpFcUpdateStateData((PCWNF_STATE_NAME)Target,
                                       Records,
                                       (Count + 1) * sizeof(*Records),
                                       NULL,
                                       NULL,
                                       Stamp,
                                       TRUE);
        if (Status != STATUS_UNSUCCESSFUL)
            break;
    }

    RtlpFreeMemory(Records, TAG_FEATURE_USAGE);
    return Status;
}

/* FUNCTIONS ******************************************************************/

/**
 * @brief
 * Orders configuration entries by feature id, then by falling priority.
 */
LONG
NTAPI
RtlpFcCompareEntries(
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *First,
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *Second)
{
    ULONG FirstPriority;
    ULONG SecondPriority;

    if (First->Configuration.FeatureId != Second->Configuration.FeatureId)
        return (First->Configuration.FeatureId < Second->Configuration.FeatureId) ? -1 : 1;

    FirstPriority = First->Configuration.Flags & RTL_FC_PRIORITY_MASK;
    SecondPriority = Second->Configuration.Flags & RTL_FC_PRIORITY_MASK;
    if (FirstPriority == SecondPriority)
        return 0;

    return (FirstPriority > SecondPriority) ? -1 : 1;
}

/**
 * @brief
 * Orders usage subscriptions by feature id, reporting kind and target.
 */
LONG
NTAPI
RtlpFcCompareSubscriptions(
    _In_ const RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS *First,
    _In_ const RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS *Second)
{
    if (First->FeatureId != Second->FeatureId)
        return (First->FeatureId < Second->FeatureId) ? -1 : 1;

    if (First->ReportingKind != Second->ReportingKind)
        return (First->ReportingKind < Second->ReportingKind) ? -1 : 1;

    if (First->ReportingTarget.Data[0] != Second->ReportingTarget.Data[0])
        return (First->ReportingTarget.Data[0] < Second->ReportingTarget.Data[0]) ? -1 : 1;

    if (First->ReportingTarget.Data[1] != Second->ReportingTarget.Data[1])
        return (First->ReportingTarget.Data[1] < Second->ReportingTarget.Data[1]) ? -1 : 1;

    return 0;
}

/**
 * @brief
 * Turns the feature id stored in a registry key name into the real one.
 */
RTL_FEATURE_ID
NTAPI
RtlpFcDecodeRegistryFeatureId(
    _In_ ULONG RegistryId)
{
    ULONG Value = RegistryId ^ 0x833EA8FF;

    Value = (Value >> 1) | (Value << 31);
    return RtlUlongByteSwap(Value ^ 0x8FB23D4F) ^ 0x74161A4E;
}

/**
 * @brief
 * Turns a feature id into the form the registry stores it in.
 */
ULONG
NTAPI
RtlpFcEncodeRegistryFeatureId(
    _In_ RTL_FEATURE_ID FeatureId)
{
    ULONG Value = RtlUlongByteSwap(FeatureId ^ 0x74161A4E) ^ 0x8FB23D4F;

    Value = (Value << 1) | (Value >> 31);
    return Value ^ 0x833EA8FF;
}

/**
 * @brief
 * Checks that a configuration table is sorted, free of duplicates and holds
 * only known enabled states.
 */
NTSTATUS
NTAPI
RtlpFcValidateFeatureTable(
    _In_reads_bytes_opt_(Size) const VOID *Buffer,
    _In_ SIZE_T Size)
{
    const RTL_FEATURE_TABLE *Table = Buffer;
    ULONGLONG Needed;
    ULONG State;
    ULONG Index;

    if (!Table)
        return Size ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;

    if ((Size < sizeof(ULONG)) || ((ULONG_PTR)Table & (sizeof(ULONG) - 1)))
        return STATUS_INVALID_PARAMETER;

    Needed = (ULONGLONG)Table->Count * sizeof(Table->Entries[0]) + FIELD_OFFSET(RTL_FEATURE_TABLE, Entries);
    if (Needed > Size)
        return STATUS_INVALID_PARAMETER;

    for (Index = 0; Index < Table->Count; Index++)
    {
        if (Index && (RtlpFcCompareEntries(&Table->Entries[Index - 1], &Table->Entries[Index]) >= 0))
            return STATUS_INVALID_PARAMETER;

        State = Table->Entries[Index].Configuration.Flags & RTL_FC_ENABLED_STATE_MASK;
        if (State == RTL_FC_ENABLED_STATE_MASK)
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Checks that a usage subscription table is sorted and free of duplicates.
 */
NTSTATUS
NTAPI
RtlpFcValidateSubscriptionTable(
    _In_reads_bytes_opt_(Size) const VOID *Buffer,
    _In_ SIZE_T Size)
{
    const RTL_FEATURE_SUBSCRIPTION_TABLE *Table = Buffer;
    ULONGLONG Needed;
    ULONG Index;

    if (!Table)
        return Size ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;

    if ((Size < sizeof(ULONG)) || ((ULONG_PTR)Table & (sizeof(ULONG) - 1)))
        return STATUS_INVALID_PARAMETER;

    Needed = (ULONGLONG)Table->Count * sizeof(Table->Entries[0]) + FIELD_OFFSET(RTL_FEATURE_SUBSCRIPTION_TABLE, Entries);
    if (Needed > Size)
        return STATUS_INVALID_PARAMETER;

    for (Index = 1; Index < Table->Count; Index++)
    {
        if (RtlpFcCompareSubscriptions(&Table->Entries[Index - 1], &Table->Entries[Index]) >= 0)
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Looks a feature up in a set of tables.
 *
 * @return
 * STATUS_NO_DATA_DETECTED when no table exists at all. STATUS_BUFFER_ALL_ZEROS
 * when the feature has no configuration but has usage subscriptions, and
 * STATUS_NOT_FOUND when it has neither. Entry is filled in for all three.
 */
NTSTATUS
NTAPI
RtlpFcQueryFromBuffers(
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry)
{
    const RTL_FEATURE_TABLE *Table;
    const RTL_FEATURE_CONFIGURATION_ENTRY *Found = NULL;
    ULONG Index;

    if ((ULONG)ConfigurationType >= RtlFeatureConfigurationCount)
        return STATUS_INVALID_PARAMETER;

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (Buffers[Index].Buffer)
            break;
    }

    if (Index == SystemFeatureConfigurationSectionTypeCount)
        return STATUS_NO_DATA_DETECTED;

    /* Boot and runtime configurations live in the sections of the same number */
    Table = Buffers[ConfigurationType].Buffer;
    if (Table && Table->Count)
        Found = RtlpFcFindFirstRecord(Table->Entries, Table->Count, FeatureId);

    if (Found)
    {
        *Entry = *Found;
    }
    else
    {
        RtlZeroMemory(Entry, sizeof(*Entry));
        Entry->Configuration.FeatureId = FeatureId;
    }

    RtlpFcApplySubscriptions(&Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers], Entry);

    if (Found || (Entry->Configuration.Flags & RTL_FC_WEXP_CONFIGURATION))
        return STATUS_SUCCESS;

    return (Entry->Configuration.Flags & RTL_FC_HAS_SUBSCRIPTIONS) ? STATUS_BUFFER_ALL_ZEROS : STATUS_NOT_FOUND;
}

/**
 * @brief
 * Copies every configuration of one type out of a set of tables.
 *
 * @param[in] Internal
 * TRUE to copy whole entries, FALSE to copy only the public configurations.
 *
 * @param[in,out] Count
 * The room in Configurations on input, the number of configurations on output.
 *
 * @return
 * STATUS_BUFFER_OVERFLOW when the configurations do not fit.
 */
NTSTATUS
NTAPI
RtlpFcCopyAllFromBuffers(
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _In_ BOOLEAN Internal,
    _Out_writes_opt_(*Count) PVOID Configurations,
    _Inout_ PSIZE_T Count)
{
    const RTL_FEATURE_TABLE *Table;
    PRTL_FEATURE_CONFIGURATION Public;
    SIZE_T Room;
    ULONG Index;

    if ((ULONG)ConfigurationType >= RtlFeatureConfigurationCount)
        return STATUS_INVALID_PARAMETER;

    Table = Buffers[ConfigurationType].Buffer;
    if (!Table)
    {
        *Count = 0;
        return STATUS_SUCCESS;
    }

    Room = *Count;
    *Count = Table->Count;
    if (Table->Count > Room)
        return STATUS_BUFFER_OVERFLOW;

    if (Internal)
    {
        RtlCopyMemory(Configurations, Table->Entries, (SIZE_T)Table->Count * sizeof(Table->Entries[0]));
        return STATUS_SUCCESS;
    }

    Public = Configurations;
    for (Index = 0; Index < Table->Count; Index++)
        Public[Index] = Table->Entries[Index].Configuration;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Copies every usage subscription out of a set of tables.
 *
 * @return
 * STATUS_BUFFER_OVERFLOW when the subscriptions do not fit.
 */
NTSTATUS
NTAPI
RtlpFcCopySubscriptionsFromBuffers(
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _Out_writes_opt_(*Count) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Subscriptions,
    _Inout_ PSIZE_T Count)
{
    const RTL_FEATURE_SUBSCRIPTION_TABLE *Table;
    SIZE_T Room;

    Table = Buffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer;
    if (!Table)
    {
        *Count = 0;
        return STATUS_SUCCESS;
    }

    Room = *Count;
    *Count = Table->Count;
    if (Table->Count > Room)
        return STATUS_BUFFER_OVERFLOW;

    RtlCopyMemory(Subscriptions, Table->Entries, (SIZE_T)Table->Count * sizeof(Table->Entries[0]));
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Hands a usage report to every target subscribed to it.
 *
 * @return
 * STATUS_NOT_FOUND when no target took the report.
 */
NTSTATUS
NTAPI
RtlpFcSendUsageNotifications(
    _In_ const RTL_FEATURE_USAGE_REPORT *Report,
    _In_reads_bytes_opt_(Size) const VOID *SubscriptionTable,
    _In_ SIZE_T Size)
{
    const RTL_FEATURE_SUBSCRIPTION_TABLE *Table = SubscriptionTable;
    const RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS *Subscription;
    NTSTATUS Result = STATUS_NOT_FOUND;
    NTSTATUS Status;
    ULONG Index;

    if (!Size || !Table)
        return Result;

    for (Index = 0; Index < Table->Count; Index++)
    {
        Subscription = &Table->Entries[Index];
        if ((Subscription->FeatureId != Report->FeatureId) ||
            (Subscription->ReportingKind != Report->ReportingKind))
        {
            continue;
        }

        /* WEXP only subscriptions want WEXP reports */
        if ((Subscription->ReportingOptions & 1) && !(Report->ReportingOptions & 1))
            continue;

        Status = RtlpFcNotifyUsageTarget(Report, &Subscription->ReportingTarget);
        if (NT_SUCCESS(Status))
            Result = Status;
    }

    return Result;
}

/* EOF */
