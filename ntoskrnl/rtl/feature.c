/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Feature configuration and usage reporting
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#include <featcfg.h>

#define NDEBUG
#include <debug.h>

/* PRIVATE FUNCTIONS **********************************************************/

/* Nothing may be looked up at raised IRQL once the system is going down */
static
BOOLEAN
RtlpFcIsStoreUnavailable(VOID)
{
    return (KeGetCurrentIrql() > APC_LEVEL) && (KiBugCheckData[0] != 0);
}

/* FUNCTIONS ******************************************************************/

/**
 * @brief
 * Reads the configuration of a staged feature.
 *
 * @param[out] ChangeStamp
 * Receives the stamp of the tables the lookup used, also when nothing was found.
 *
 * @return
 * STATUS_NOT_FOUND when the feature has no configuration, STATUS_NO_DATA_DETECTED
 * when no configuration has been loaded at all.
 */
NTSTATUS
NTAPI
RtlQueryFeatureConfiguration(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Inout_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PRTL_FEATURE_CONFIGURATION Configuration)
{
    RTL_FEATURE_CONFIGURATION_ENTRY Entry;
    const RTL_FEATURE_BUFFER *Buffers;
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;
    PVOID Store;

    if (RtlpFcIsStoreUnavailable())
        return STATUS_NO_DATA_DETECTED;

    Store = CmReferenceFeatureStore(&Stamp, &Buffers);
    Status = RtlpFcQueryFromBuffers(Buffers, FeatureId, ConfigurationType, &Entry);
    CmDereferenceFeatureStore(Store);

    if (NT_SUCCESS(Status))
    {
        *Configuration = Entry.Configuration;
        *ChangeStamp = Stamp;
        return STATUS_SUCCESS;
    }

    if ((Status == STATUS_NOT_FOUND) || (Status == STATUS_NO_DATA_DETECTED))
        *ChangeStamp = Stamp;

    return Status;
}

/**
 * @brief
 * Returns the stamp that changes whenever any feature configuration does.
 */
RTL_FEATURE_CHANGE_STAMP
NTAPI
RtlQueryFeatureConfigurationChangeStamp(VOID)
{
    return CmQueryFeatureChangeStamp();
}

/**
 * @brief
 * Registers a callback that runs on a worker thread after configuration changes.
 *
 * @param[in] ChangeStamp
 * The stamp the caller last saw. The callback runs right away when it is stale.
 */
NTSTATUS
NTAPI
RtlRegisterFeatureConfigurationChangeNotification(
    _In_ PRTL_FEATURE_CONFIGURATION_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PVOID *NotificationHandle)
{
    if ((KeGetCurrentIrql() != PASSIVE_LEVEL) && (KiBugCheckData[0] != 0))
        return STATUS_NOT_SUPPORTED;

    return CmRegisterFeatureChangeCallback(Callback, Context, ChangeStamp, NotificationHandle);
}

NTSTATUS
NTAPI
RtlUnregisterFeatureConfigurationChangeNotification(
    _In_ PVOID NotificationHandle)
{
    CmUnregisterFeatureChangeCallback(NotificationHandle);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Queues a feature usage report for the targets subscribed to it.
 *
 * @return
 * STATUS_INSUFFICIENT_RESOURCES when too many reports are already waiting.
 */
NTSTATUS
NTAPI
RtlNotifyFeatureUsage(
    _In_ PRTL_FEATURE_USAGE_REPORT Report)
{
    return CmNotifyFeatureUsage(Report);
}

NTSTATUS
NTAPI
RtlRegisterFeatureUsageProvider(
    _In_ PVOID Callback,
    _In_ PVOID Registration,
    _Out_opt_ PVOID *ProviderHandle)
{
    UNREFERENCED_PARAMETER(Callback);
    UNREFERENCED_PARAMETER(Registration);

    if (ProviderHandle != NULL)
        *ProviderHandle = NULL;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RtlUnregisterFeatureUsageProvider(
    _In_ PVOID ProviderHandle)
{
    UNREFERENCED_PARAMETER(ProviderHandle);
    return STATUS_SUCCESS;
}

VOID
NTAPI
RtlArmFeatureUsageProviderFlushNotification(
    _In_ PVOID ProviderHandle)
{
    UNREFERENCED_PARAMETER(ProviderHandle);
}

/**
 * @brief
 * Counts a use of a staged feature. Usage counts only feed telemetry, which
 * is not collected.
 */
VOID
NTAPI
RtlRecordFeatureUsage(
    _In_ PVOID FeatureUsage,
    _In_ ULONG64 Count)
{
    UNREFERENCED_PARAMETER(FeatureUsage);
    UNREFERENCED_PARAMETER(Count);
}

/* EOF */
