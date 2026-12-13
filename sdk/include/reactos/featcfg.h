/*
 * PROJECT:     ReactOS Kernel and NT Layer DLL
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Feature configuration store shared by ntdll and the kernel
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Store flags kept beside each configuration */
#define RTL_FC_STORE_APPLIES_TO_BOOT    0x00000001
#define RTL_FC_STORE_GROUP_BYPASS       0x00000002

/* Bits of RTL_FEATURE_CONFIGURATION::Flags */
#define RTL_FC_PRIORITY_MASK            0x0000000F
#define RTL_FC_ENABLED_STATE_SHIFT      4
#define RTL_FC_ENABLED_STATE_MASK       0x00000030
#define RTL_FC_WEXP_CONFIGURATION       0x00000040
#define RTL_FC_HAS_SUBSCRIPTIONS        0x00000080
#define RTL_FC_VARIANT_SHIFT            8
#define RTL_FC_VARIANT_MASK             0x00003F00
#define RTL_FC_PAYLOAD_KIND_SHIFT       14
#define RTL_FC_PAYLOAD_KIND_MASK        0x0000C000

/* Usage report targets hold this many bytes of reports at most */
#define RTL_FC_USAGE_TARGET_SIZE        0x1000

/* One record of a configuration table */
typedef struct _RTL_FEATURE_CONFIGURATION_ENTRY
{
    RTL_FEATURE_CONFIGURATION Configuration;
    ULONG StoreFlags;
} RTL_FEATURE_CONFIGURATION_ENTRY, *PRTL_FEATURE_CONFIGURATION_ENTRY;

/* Sorted by feature id, then by falling priority */
typedef struct _RTL_FEATURE_TABLE
{
    ULONG Count;
    RTL_FEATURE_CONFIGURATION_ENTRY Entries[ANYSIZE_ARRAY];
} RTL_FEATURE_TABLE, *PRTL_FEATURE_TABLE;

/* Sorted by feature id, reporting kind and target */
typedef struct _RTL_FEATURE_SUBSCRIPTION_TABLE
{
    ULONG Count;
    RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Entries[ANYSIZE_ARRAY];
} RTL_FEATURE_SUBSCRIPTION_TABLE, *PRTL_FEATURE_SUBSCRIPTION_TABLE;

/* A table and the change stamp it was published with */
typedef struct _RTL_FEATURE_BUFFER
{
    RTL_FEATURE_CHANGE_STAMP ChangeStamp;
    PVOID Buffer;
    SIZE_T Size;
} RTL_FEATURE_BUFFER, *PRTL_FEATURE_BUFFER;

/* Report record kept in the state data of a usage target */
typedef struct _RTL_FEATURE_USAGE_RECORD
{
    RTL_FEATURE_ID FeatureId;
    USHORT ReportingKind;
    USHORT Reserved;
} RTL_FEATURE_USAGE_RECORD, *PRTL_FEATURE_USAGE_RECORD;

#define RTL_FC_OVERWRITE_REQUEST_SIZE \
    (FIELD_OFFSET(SYSTEM_FEATURE_CONFIGURATION_UPDATE, Overwrite) + \
     RTL_FIELD_SIZE(SYSTEM_FEATURE_CONFIGURATION_UPDATE, Overwrite))

extern const WNF_STATE_NAME RtlpFcChangeStateName;
extern const GUID RtlpFcChangeTypeId;

LONG
NTAPI
RtlpFcCompareEntries(
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *First,
    _In_ const RTL_FEATURE_CONFIGURATION_ENTRY *Second);

LONG
NTAPI
RtlpFcCompareSubscriptions(
    _In_ const RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS *First,
    _In_ const RTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS *Second);

RTL_FEATURE_ID
NTAPI
RtlpFcDecodeRegistryFeatureId(
    _In_ ULONG RegistryId);

ULONG
NTAPI
RtlpFcEncodeRegistryFeatureId(
    _In_ RTL_FEATURE_ID FeatureId);

NTSTATUS
NTAPI
RtlpFcValidateFeatureTable(
    _In_reads_bytes_opt_(Size) const VOID *Buffer,
    _In_ SIZE_T Size);

NTSTATUS
NTAPI
RtlpFcValidateSubscriptionTable(
    _In_reads_bytes_opt_(Size) const VOID *Buffer,
    _In_ SIZE_T Size);

NTSTATUS
NTAPI
RtlpFcQueryFromBuffers(
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry);

NTSTATUS
NTAPI
RtlpFcCopyAllFromBuffers(
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _In_ BOOLEAN Internal,
    _Out_writes_opt_(*Count) PVOID Configurations,
    _Inout_ PSIZE_T Count);

NTSTATUS
NTAPI
RtlpFcCopySubscriptionsFromBuffers(
    _In_reads_(SystemFeatureConfigurationSectionTypeCount) const RTL_FEATURE_BUFFER *Buffers,
    _Out_writes_opt_(*Count) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Subscriptions,
    _Inout_ PSIZE_T Count);

NTSTATUS
NTAPI
RtlpFcSendUsageNotifications(
    _In_ const RTL_FEATURE_USAGE_REPORT *Report,
    _In_reads_bytes_opt_(Size) const VOID *SubscriptionTable,
    _In_ SIZE_T Size);

/* Feature configuration exports */

NTSTATUS
NTAPI
RtlQueryFeatureConfiguration(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Inout_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PRTL_FEATURE_CONFIGURATION Configuration);

RTL_FEATURE_CHANGE_STAMP
NTAPI
RtlQueryFeatureConfigurationChangeStamp(VOID);

NTSTATUS
NTAPI
RtlQueryInternalFeatureConfiguration(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry);

NTSTATUS
NTAPI
RtlNotifyFeatureUsage(
    _In_ PRTL_FEATURE_USAGE_REPORT Report);

NTSTATUS
NTAPI
RtlRegisterFeatureConfigurationChangeNotification(
    _In_ PRTL_FEATURE_CONFIGURATION_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PVOID *NotificationHandle);

NTSTATUS
NTAPI
RtlUnregisterFeatureConfigurationChangeNotification(
    _In_ PVOID NotificationHandle);

#ifdef __cplusplus
}
#endif
