/*
 * PROJECT:     ReactOS NT User-Mode DLL
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Feature configuration store and feature toggles
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntdll.h>
#include <featcfg.h>

#define NDEBUG
#include <debug.h>

/* Thread pool work objects, implemented in the runtime library */
NTSTATUS
NTAPI
TpAllocWork(
    _Out_ PTP_WORK *Work,
    _In_ PTP_WORK_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PTP_CALLBACK_ENVIRON Environment);

VOID
NTAPI
TpPostWork(
    _In_ PTP_WORK Work);

VOID
NTAPI
TpWaitForWork(
    _In_ PTP_WORK Work,
    _In_ BOOL CancelPending);

VOID
NTAPI
TpReleaseWork(
    _In_ PTP_WORK Work);

/* GLOBALS ********************************************************************/

/* Bits of the feature descriptor wil passes in and gets back */
#define RTLP_FT_STATE_DISABLED          0x00000010
#define RTLP_FT_STATE_ENABLED           0x00000020
#define RTLP_FT_GROUP_BYPASS            0x00000080
#define RTLP_FT_HAS_SUBSCRIPTIONS       0x00000100
#define RTLP_FT_CACHE_MASK              0x0000000F
#define RTLP_FT_STORE_MASK              0x0E000000
#define RTLP_FT_STORE_BOOT              0x02000000
#define RTLP_FT_TEST_READY_INVERTS      0x01000000

/* Reporting kinds wil sends for a feature in use */
#define RTLP_FT_REPORT_ENABLED_USE      2
#define RTLP_FT_REPORT_DISABLED_USE     6

/* Feature that marks test ready media, which flips some defaults */
#define RTLP_FT_TEST_READY_MEDIA_ID     50550682

typedef struct _RTLP_FC_REGISTRATION
{
    LIST_ENTRY Link;
    PRTL_FEATURE_CONFIGURATION_CHANGE_CALLBACK Callback;
    PVOID Context;
    RTL_SRWLOCK CallLock;
    PTP_WORK Work;
} RTLP_FC_REGISTRATION, *PRTLP_FC_REGISTRATION;

/* Mapped views of the kernel sections; readers hold the data lock shared */
static RTL_SRWLOCK RtlpFcDataLock;
static RTL_SRWLOCK RtlpFcUpdateLock;
static RTL_FEATURE_BUFFER RtlpFcBuffers[SystemFeatureConfigurationSectionTypeCount];
static RTL_FEATURE_CHANGE_STAMP RtlpFcBuffersStamp;

static RTL_RUN_ONCE RtlpFcSubscribeOnce = RTL_RUN_ONCE_INIT;
static PVOID RtlpFcWnfSubscription;
static RTL_SRWLOCK RtlpFcCallbackLock;
static LIST_ENTRY RtlpFcCallbackList = {&RtlpFcCallbackList, &RtlpFcCallbackList};

static RTL_RUN_ONCE RtlpFtInitOnce = RTL_RUN_ONCE_INIT;
static BOOLEAN RtlpFtTestReadyMedia;
static volatile LONG RtlpFtChangeToken;
static PVOID RtlpFtChangeRegistration;

/* The kernel appends the stamp after the Windows 7 layout of the shared page */
C_ASSERT(FIELD_OFFSET(KUSER_SHARED_DATA, FeatureConfigurationChangeStamp) == 0x728);

/* PRIVATE FUNCTIONS **********************************************************/

static
RTL_FEATURE_CHANGE_STAMP
RtlpFcReadSharedStamp(VOID)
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
 * Maps the sections that changed since the views were last refreshed.
 *
 * @param[in] Wait
 * FALSE to give up with STATUS_CANT_WAIT when another thread is refreshing.
 */
static
NTSTATUS
RtlpFcRefreshBuffers(
    _In_ BOOLEAN Wait,
    _In_ RTL_FEATURE_CHANGE_STAMP Target)
{
    SYSTEM_FEATURE_CONFIGURATION_SECTIONS_REQUEST Request;
    SYSTEM_FEATURE_CONFIGURATION_SECTIONS_INFORMATION Information;
    RTL_FEATURE_BUFFER Mapped[SystemFeatureConfigurationSectionTypeCount];
    PVOID Retired[SystemFeatureConfigurationSectionTypeCount];
    PSYSTEM_FEATURE_CONFIGURATION_SECTION_DESCRIPTOR Descriptor;
    SIZE_T ViewSize;
    PVOID View;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    RtlZeroMemory(&Information, sizeof(Information));
    RtlZeroMemory(Mapped, sizeof(Mapped));
    RtlZeroMemory(Retired, sizeof(Retired));

    if (LdrpShutdownInProgress)
        return STATUS_SHUTDOWN_IN_PROGRESS;

    if (Wait)
        RtlAcquireSRWLockExclusive(&RtlpFcUpdateLock);
    else if (!RtlTryAcquireSRWLockExclusive(&RtlpFcUpdateLock))
        return STATUS_CANT_WAIT;

    /* Only refreshers change the views, and they all hold the update lock */
    if (RtlpFcBuffersStamp >= Target)
        goto Quit;

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
        Request.PreviousChangeStamps[Index] = RtlpFcBuffers[Index].ChangeStamp;

    Status = NtQuerySystemInformationEx(SystemFeatureConfigurationSectionInformation,
                                        &Request,
                                        sizeof(Request),
                                        &Information,
                                        sizeof(Information),
                                        NULL);
    if (!NT_SUCCESS(Status))
        goto Quit;

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        Descriptor = &Information.Descriptors[Index];
        Mapped[Index].ChangeStamp = Descriptor->ChangeStamp;
        if (!Descriptor->Section)
            continue;

        View = NULL;
        ViewSize = 0;
        Status = ZwMapViewOfSection(Descriptor->Section,
                                    NtCurrentProcess(),
                                    &View,
                                    0,
                                    0,
                                    NULL,
                                    &ViewSize,
                                    ViewShare,
                                    0,
                                    PAGE_READONLY);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Mapped[Index].Buffer = View;
        Mapped[Index].Size = Descriptor->Size;
    }

    /* Types the caller was current on come back with a zero stamp and keep their views */
    RtlAcquireSRWLockExclusive(&RtlpFcDataLock);
    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (!Mapped[Index].ChangeStamp)
            continue;

        Retired[Index] = RtlpFcBuffers[Index].Buffer;
        RtlpFcBuffers[Index] = Mapped[Index];
        Mapped[Index].Buffer = NULL;
    }
    RtlpFcBuffersStamp = Information.OverallChangeStamp;
    RtlReleaseSRWLockExclusive(&RtlpFcDataLock);

Quit:
    RtlReleaseSRWLockExclusive(&RtlpFcUpdateLock);

    for (Index = 0; Index < SystemFeatureConfigurationSectionTypeCount; Index++)
    {
        if (Mapped[Index].Buffer)
            NtUnmapViewOfSection(NtCurrentProcess(), Mapped[Index].Buffer);
        if (Retired[Index])
            NtUnmapViewOfSection(NtCurrentProcess(), Retired[Index]);
        if (Information.Descriptors[Index].Section)
            NtClose(Information.Descriptors[Index].Section);
    }

    return Status;
}

/**
 * @brief
 * Brings the views up to date and locks them for reading.
 *
 * @return
 * On success the caller must call RtlpFcReleaseBuffers.
 */
static
NTSTATUS
RtlpFcAcquireBuffers(
    _In_ BOOLEAN Wait,
    _Out_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp)
{
    RTL_FEATURE_CHANGE_STAMP Target = RtlpFcReadSharedStamp();
    NTSTATUS Status;

    RtlAcquireSRWLockShared(&RtlpFcDataLock);
    if (RtlpFcBuffersStamp >= Target)
    {
        *ChangeStamp = RtlpFcBuffersStamp;
        return STATUS_SUCCESS;
    }
    RtlReleaseSRWLockShared(&RtlpFcDataLock);

    Status = RtlpFcRefreshBuffers(Wait, Target);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlAcquireSRWLockShared(&RtlpFcDataLock);
    *ChangeStamp = RtlpFcBuffersStamp;
    return STATUS_SUCCESS;
}

static
VOID
RtlpFcReleaseBuffers(VOID)
{
    RtlReleaseSRWLockShared(&RtlpFcDataLock);
}

/**
 * @brief
 * Asks the kernel for one feature when the views cannot be used.
 */
static
NTSTATUS
RtlpFcQueryFromKernel(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry)
{
    SYSTEM_FEATURE_CONFIGURATION_QUERY Query;
    SYSTEM_FEATURE_CONFIGURATION_INFORMATION Information;
    NTSTATUS Status;

    Query.ConfigurationType = ConfigurationType;
    Query.FeatureId = FeatureId;
    RtlZeroMemory(&Information, sizeof(Information));

    Status = NtQuerySystemInformationEx(SystemFeatureConfigurationInformation,
                                        &Query,
                                        sizeof(Query),
                                        &Information,
                                        sizeof(Information),
                                        NULL);
    if (NT_SUCCESS(Status))
    {
        *ChangeStamp = Information.ChangeStamp;
        Entry->Configuration = Information.Configuration;
        Entry->StoreFlags = 0;
        return STATUS_SUCCESS;
    }

    if ((Status == STATUS_NOT_FOUND) || (Status == STATUS_NO_DATA_DETECTED))
        *ChangeStamp = Information.ChangeStamp;

    return Status;
}

static
VOID
RtlpFcPostChangeCallbacks(VOID)
{
    PLIST_ENTRY Entry;

    RtlAcquireSRWLockShared(&RtlpFcCallbackLock);
    for (Entry = RtlpFcCallbackList.Flink; Entry != &RtlpFcCallbackList; Entry = Entry->Flink)
        TpPostWork(CONTAINING_RECORD(Entry, RTLP_FC_REGISTRATION, Link)->Work);
    RtlReleaseSRWLockShared(&RtlpFcCallbackLock);
}

static
NTSTATUS
NTAPI
RtlpFcChangeStateCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(ChangeStamp);
    UNREFERENCED_PARAMETER(TypeId);
    UNREFERENCED_PARAMETER(CallbackContext);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);

    RtlpFcRefreshBuffers(TRUE, RtlpFcReadSharedStamp());
    RtlpFcPostChangeCallbacks();
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Subscribes to the kernel's change notification, starting after the change
 * the current state data already describes.
 */
static
NTSTATUS
RtlpFcStartChangeSubscription(VOID)
{
    RTL_FEATURE_CHANGE_STAMP Data = 0;
    WNF_CHANGE_STAMP Stamp = 0;
    ULONG Size = sizeof(Data);
    NTSTATUS Status;

    Status = NtQueryWnfStateData(&RtlpFcChangeStateName,
                                 (PCWNF_TYPE_ID)&RtlpFcChangeTypeId,
                                 NULL,
                                 &Stamp,
                                 &Data,
                                 &Size);
    if (!NT_SUCCESS(Status) && (Status != STATUS_BUFFER_TOO_SMALL))
        return Status;

    return RtlSubscribeWnfStateChangeNotification(&RtlpFcWnfSubscription,
                                                  RtlpFcChangeStateName,
                                                  Stamp,
                                                  RtlpFcChangeStateCallback,
                                                  NULL,
                                                  NULL,
                                                  0);
}

static
VOID
NTAPI
RtlpFcRegistrationWork(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_WORK Work)
{
    PRTLP_FC_REGISTRATION Registration = Context;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Work);

    RtlAcquireSRWLockExclusive(&Registration->CallLock);
    Registration->Callback(Registration->Context);
    RtlReleaseSRWLockExclusive(&Registration->CallLock);
}

static
NTSTATUS
RtlpFcUpdateSubscriptions(
    _In_reads_(Count) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Subscriptions,
    _In_ SIZE_T Count,
    _In_ BOOLEAN Remove)
{
    PSYSTEM_FEATURE_USAGE_SUBSCRIPTION_UPDATE Request;
    ULONGLONG Bytes;
    NTSTATUS Status;
    ULONG Index;

    if (Count > MAXULONG)
        return STATUS_INVALID_PARAMETER;

    Bytes = (ULONGLONG)Count * sizeof(Request->Subscriptions[0]);
    if ((Bytes > MAXULONG) || (Bytes + FIELD_OFFSET(SYSTEM_FEATURE_USAGE_SUBSCRIPTION_UPDATE, Subscriptions) > MAXULONG))
        return STATUS_INTEGER_OVERFLOW;

    Bytes += FIELD_OFFSET(SYSTEM_FEATURE_USAGE_SUBSCRIPTION_UPDATE, Subscriptions);
    Request = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)Bytes);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    Request->SubscriptionCount = (ULONG)Count;
    for (Index = 0; Index < Count; Index++)
    {
        Request->Subscriptions[Index].Remove = Remove;
        Request->Subscriptions[Index].Details = Subscriptions[Index];
    }

    Status = NtSetSystemInformation(SystemFeatureUsageSubscriptionInformation, Request, (ULONG)Bytes);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Request);

    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}

/**
 * @brief
 * Reads a REG_DWORD value from an absolute registry path.
 */
static
NTSTATUS
RtlpFcReadRegistryDword(
    _In_ PCUNICODE_STRING KeyPath,
    _In_ PCUNICODE_STRING ValueName,
    _Out_ PULONG Value)
{
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Information = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES Attributes;
    ULONG ResultLength;
    NTSTATUS Status;
    HANDLE Key;

    InitializeObjectAttributes(&Attributes, (PUNICODE_STRING)KeyPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryValueKey(Key,
                             (PUNICODE_STRING)ValueName,
                             KeyValuePartialInformation,
                             Information,
                             sizeof(Buffer),
                             &ResultLength);
    NtClose(Key);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((Information->Type != REG_DWORD) || (Information->DataLength != sizeof(ULONG)))
        return STATUS_OBJECT_TYPE_MISMATCH;

    *Value = *(PULONG)Information->Data;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Checks whether the active enterprise control set lists a feature.
 */
static
BOOLEAN
RtlpFcIsListedForEnterprise(
    _In_ ULONG RegistryId,
    _In_ ULONG ActiveConfig)
{
    WCHAR PathBuffer[150];
    WCHAR NameBuffer[32];
    UNICODE_STRING Path;
    UNICODE_STRING Name;
    UNICODE_STRING Number;
    WCHAR NumberBuffer[12];
    ULONG Value = 0;

    RtlInitEmptyUnicodeString(&Path, PathBuffer, sizeof(PathBuffer));
    RtlInitEmptyUnicodeString(&Name, NameBuffer, sizeof(NameBuffer));
    RtlInitEmptyUnicodeString(&Number, NumberBuffer, sizeof(NumberBuffer));

    if (!NT_SUCCESS(RtlAppendUnicodeToString(&Path,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FeatureManagement\\EnterpriseTempControls\\")) ||
        !NT_SUCCESS(RtlIntegerToUnicodeString(ActiveConfig, 10, &Number)) ||
        !NT_SUCCESS(RtlAppendUnicodeStringToString(&Path, &Number)) ||
        !NT_SUCCESS(RtlIntegerToUnicodeString(RegistryId, 10, &Name)))
    {
        return FALSE;
    }

    if (!NT_SUCCESS(RtlpFcReadRegistryDword(&Path, &Name, &Value)))
        return FALSE;

    return Value != 0;
}

static
VOID
NTAPI
RtlpFtConfigurationChanged(
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    InterlockedIncrement(&RtlpFtChangeToken);
}

static
ULONG
NTAPI
RtlpFtInitialize(
    _Inout_ PRTL_RUN_ONCE RunOnce,
    _Inout_opt_ PVOID Parameter,
    _Inout_opt_ PVOID *Context)
{
    RTL_FEATURE_CONFIGURATION Configuration;
    RTL_FEATURE_CHANGE_STAMP Stamp = 0;

    UNREFERENCED_PARAMETER(RunOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    RtlZeroMemory(&Configuration, sizeof(Configuration));
    RtlpFtTestReadyMedia =
        NT_SUCCESS(RtlQueryFeatureConfiguration(RTLP_FT_TEST_READY_MEDIA_ID,
                                                RtlFeatureConfigurationBoot,
                                                &Stamp,
                                                &Configuration)) &&
        (Configuration.EnabledState == FeatureEnabledStateEnabled);

    return NT_SUCCESS(RtlRegisterFeatureConfigurationChangeNotification(RtlpFtConfigurationChanged,
                                                                        NULL,
                                                                        NULL,
                                                                        &RtlpFtChangeRegistration));
}

/**
 * @brief
 * Folds the stored configuration of a feature into a wil feature descriptor.
 */
static
ULONG64
RtlpFtQueryConfiguration(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ ULONG64 Descriptor)
{
    RTL_FEATURE_CONFIGURATION_ENTRY Entry;
    RTL_FEATURE_CHANGE_STAMP Stamp = 0;
    RTL_FEATURE_CONFIGURATION_TYPE Type;
    ULONG High = (ULONG)(Descriptor >> 32);
    ULONG Low = (ULONG)Descriptor;
    ULONG State;
    NTSTATUS Status;

    RtlRunOnceExecuteOnce(&RtlpFtInitOnce, RtlpFtInitialize, NULL, NULL);

    Type = ((High & RTLP_FT_STORE_MASK) == RTLP_FT_STORE_BOOT) ? RtlFeatureConfigurationBoot
                                                              : RtlFeatureConfigurationRuntime;

    RtlZeroMemory(&Entry, sizeof(Entry));
    Status = RtlQueryInternalFeatureConfiguration(FeatureId, Type, &Stamp, &Entry);
    if (Status == STATUS_SUCCESS)
    {
        State = (Entry.Configuration.Flags & RTL_FC_ENABLED_STATE_MASK) >> RTL_FC_ENABLED_STATE_SHIFT;

        /* Test ready media reads some features the other way around */
        if (RtlpFtTestReadyMedia && (High & RTLP_FT_TEST_READY_INVERTS))
        {
            if (State == FeatureEnabledStateDisabled)
                State = FeatureEnabledStateEnabled;
            else if (State == FeatureEnabledStateEnabled)
                State = FeatureEnabledStateDisabled;
        }

        if (State == FeatureEnabledStateDisabled)
            Low |= RTLP_FT_STATE_DISABLED;
        else if (State == FeatureEnabledStateEnabled)
            Low |= RTLP_FT_STATE_ENABLED;

        if (Entry.Configuration.Flags & RTL_FC_HAS_SUBSCRIPTIONS)
            Low |= RTLP_FT_HAS_SUBSCRIPTIONS;
        if (Entry.StoreFlags & RTL_FC_STORE_GROUP_BYPASS)
            Low |= RTLP_FT_GROUP_BYPASS;

        Low &= ~RTLP_FT_CACHE_MASK;
    }
    else if ((Status == STATUS_BUFFER_ALL_ZEROS) && (Entry.Configuration.Flags & RTL_FC_HAS_SUBSCRIPTIONS))
    {
        Low |= RTLP_FT_HAS_SUBSCRIPTIONS;
    }
    else
    {
        return Descriptor;
    }

    return ((ULONG64)High << 32) | Low;
}

static
VOID
RtlpFtSendUsageNotification(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ ULONG64 Descriptor)
{
    RTL_FEATURE_USAGE_REPORT Report;

    Report.FeatureId = FeatureId;
    Report.ReportingKind = (Descriptor & RTLP_FT_STATE_ENABLED) ? RTLP_FT_REPORT_ENABLED_USE
                                                                : RTLP_FT_REPORT_DISABLED_USE;
    Report.ReportingOptions = 1;
    RtlNotifyFeatureUsage(&Report);
}

/* FUNCTIONS ******************************************************************/

/**
 * @brief
 * Reads the whole entry of a feature, store flags included.
 *
 * @return
 * STATUS_NOT_FOUND when the feature has no configuration, STATUS_NO_DATA_DETECTED
 * when no configuration exists at all.
 */
NTSTATUS
NTAPI
RtlQueryInternalFeatureConfiguration(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_ PRTL_FEATURE_CONFIGURATION_ENTRY Entry)
{
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;

    if (!NT_SUCCESS(RtlpFcAcquireBuffers(FALSE, &Stamp)))
        return RtlpFcQueryFromKernel(FeatureId, ConfigurationType, ChangeStamp, Entry);

    Status = RtlpFcQueryFromBuffers(RtlpFcBuffers, FeatureId, ConfigurationType, Entry);
    RtlpFcReleaseBuffers();

    if (NT_SUCCESS(Status))
    {
        *ChangeStamp = Stamp;
        return STATUS_SUCCESS;
    }

    if ((Status == STATUS_NOT_FOUND) || (Status == STATUS_NO_DATA_DETECTED))
        *ChangeStamp = Stamp;

    return Status;
}

/**
 * @brief
 * Reads the configuration of a staged feature.
 *
 * @remarks A runtime entry marked for boot also answers boot queries.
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
    RTL_FEATURE_CHANGE_STAMP Stamp = 0;
    NTSTATUS Status;

    RtlZeroMemory(&Entry, sizeof(Entry));

    if (ConfigurationType == RtlFeatureConfigurationBoot)
    {
        Status = RtlQueryInternalFeatureConfiguration(FeatureId, RtlFeatureConfigurationRuntime, &Stamp, &Entry);
        if (NT_SUCCESS(Status) && (Entry.StoreFlags & RTL_FC_STORE_APPLIES_TO_BOOT))
        {
            *Configuration = Entry.Configuration;
            *ChangeStamp = Stamp;
            return Status;
        }
    }

    if (!NT_SUCCESS(RtlpFcAcquireBuffers(FALSE, &Stamp)))
    {
        Status = RtlpFcQueryFromKernel(FeatureId, ConfigurationType, ChangeStamp, &Entry);
        if (Status == STATUS_SUCCESS)
            *Configuration = Entry.Configuration;
        return Status;
    }

    Status = RtlpFcQueryFromBuffers(RtlpFcBuffers, FeatureId, ConfigurationType, &Entry);
    RtlpFcReleaseBuffers();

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

RTL_FEATURE_CHANGE_STAMP
NTAPI
RtlQueryFeatureConfigurationChangeStamp(VOID)
{
    return RtlpFcReadSharedStamp();
}

/**
 * @brief
 * Copies the public configuration of every feature of one type.
 *
 * @return
 * STATUS_BUFFER_OVERFLOW with the needed count when the array is too small.
 */
NTSTATUS
NTAPI
RtlQueryAllFeatureConfigurations(
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_writes_to_opt_(*ConfigurationCount, *ConfigurationCount) PRTL_FEATURE_CONFIGURATION Configurations,
    _Inout_ PSIZE_T ConfigurationCount)
{
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;

    Status = RtlpFcAcquireBuffers(TRUE, &Stamp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlpFcCopyAllFromBuffers(RtlpFcBuffers, ConfigurationType, FALSE, Configurations, ConfigurationCount);
    RtlpFcReleaseBuffers();

    if (!NT_SUCCESS(Status))
        return Status;

    if (ChangeStamp)
        *ChangeStamp = Stamp;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Copies the whole entry of every feature of one type.
 */
NTSTATUS
NTAPI
RtlQueryAllInternalFeatureConfigurations(
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _Out_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_writes_to_opt_(*ConfigurationCount, *ConfigurationCount) PRTL_FEATURE_CONFIGURATION_ENTRY Configurations,
    _Inout_ PSIZE_T ConfigurationCount)
{
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;

    Status = RtlpFcAcquireBuffers(TRUE, &Stamp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlpFcCopyAllFromBuffers(RtlpFcBuffers, ConfigurationType, TRUE, Configurations, ConfigurationCount);
    RtlpFcReleaseBuffers();

    if (!NT_SUCCESS(Status))
        return Status;

    if (ChangeStamp)
        *ChangeStamp = Stamp;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Copies every runtime entry and the governed feature table.
 *
 * @remarks No governed features are kept, so that table always comes back empty.
 */
NTSTATUS
NTAPI
RtlQueryAllInternalRuntimeFeatureConfigurations(
    _Out_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _Out_writes_to_opt_(*ConfigurationCount, *ConfigurationCount) PRTL_FEATURE_CONFIGURATION_ENTRY Configurations,
    _Inout_ PSIZE_T ConfigurationCount,
    _Out_writes_bytes_to_opt_(*GovernedSize, *GovernedSize) PVOID Governed,
    _Inout_ PSIZE_T GovernedSize)
{
    const RTL_FEATURE_BUFFER *GovernedBuffer;
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;
    BOOLEAN Overflow;

    Status = RtlpFcAcquireBuffers(TRUE, &Stamp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlpFcCopyAllFromBuffers(RtlpFcBuffers,
                                      RtlFeatureConfigurationRuntime,
                                      TRUE,
                                      Configurations,
                                      ConfigurationCount);
    if (!NT_SUCCESS(Status) && (Status != STATUS_BUFFER_OVERFLOW))
        goto Quit;

    Overflow = (Status == STATUS_BUFFER_OVERFLOW);

    GovernedBuffer = &RtlpFcBuffers[SystemFeatureConfigurationSectionTypeGoverned];
    if (GovernedBuffer->Buffer && GovernedBuffer->Size)
    {
        if (Governed && (*GovernedSize >= GovernedBuffer->Size))
            RtlCopyMemory(Governed, GovernedBuffer->Buffer, GovernedBuffer->Size);
        else
            Overflow = TRUE;

        *GovernedSize = GovernedBuffer->Size;
    }
    else
    {
        *GovernedSize = 0;
    }

    if (Overflow)
    {
        Status = STATUS_BUFFER_OVERFLOW;
        goto Quit;
    }

    if (ChangeStamp)
        *ChangeStamp = Stamp;
    Status = STATUS_SUCCESS;

Quit:
    RtlpFcReleaseBuffers();
    return Status;
}

/**
 * @brief
 * Copies every usage subscription.
 */
NTSTATUS
NTAPI
RtlQueryFeatureUsageNotificationSubscriptions(
    _Out_writes_to_opt_(*SubscriptionCount, *SubscriptionCount) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS Subscriptions,
    _Inout_ PSIZE_T SubscriptionCount)
{
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;

    Status = RtlpFcAcquireBuffers(TRUE, &Stamp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlpFcCopySubscriptionsFromBuffers(RtlpFcBuffers, Subscriptions, SubscriptionCount);
    RtlpFcReleaseBuffers();

    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}

/**
 * @brief
 * Hands a feature usage report to every target subscribed to it.
 *
 * @return
 * STATUS_NOT_FOUND when no target took the report.
 */
NTSTATUS
NTAPI
RtlNotifyFeatureUsage(
    _In_ PRTL_FEATURE_USAGE_REPORT Report)
{
    RTL_FEATURE_CHANGE_STAMP Stamp;
    NTSTATUS Status;

    if (LdrpShutdownInProgress)
        return STATUS_SHUTDOWN_IN_PROGRESS;

    Status = RtlpFcAcquireBuffers(TRUE, &Stamp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlpFcSendUsageNotifications(Report,
                                          RtlpFcBuffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Buffer,
                                          RtlpFcBuffers[SystemFeatureConfigurationSectionTypeUsageTriggers].Size);
    RtlpFcReleaseBuffers();

    return Status;
}

/**
 * @brief
 * Registers a callback that runs on the thread pool after configuration changes.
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
    PRTLP_FC_REGISTRATION Registration;
    NTSTATUS Status;

    if (LdrpShutdownInProgress)
        return STATUS_SHUTDOWN_IN_PROGRESS;

    Status = RtlRunOnceBeginInitialize(&RtlpFcSubscribeOnce, 0, NULL);
    if (Status == STATUS_PENDING)
    {
        Status = RtlpFcStartChangeSubscription();
        RtlRunOnceComplete(&RtlpFcSubscribeOnce, NT_SUCCESS(Status) ? 0 : RTL_RUN_ONCE_INIT_FAILED, NULL);
    }

    if (!NT_SUCCESS(Status))
        return Status;

    Registration = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Registration));
    if (!Registration)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (!NT_SUCCESS(TpAllocWork(&Registration->Work, RtlpFcRegistrationWork, Registration, NULL)))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Registration);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Registration->Callback = Callback;
    Registration->Context = Context;
    RtlInitializeSRWLock(&Registration->CallLock);

    RtlAcquireSRWLockExclusive(&RtlpFcCallbackLock);
    InsertTailList(&RtlpFcCallbackList, &Registration->Link);
    RtlReleaseSRWLockExclusive(&RtlpFcCallbackLock);

    if (ChangeStamp && (*ChangeStamp != RtlpFcReadSharedStamp()))
        TpPostWork(Registration->Work);

    *NotificationHandle = Registration;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Removes a change callback, waiting for a run in progress to finish.
 */
NTSTATUS
NTAPI
RtlUnregisterFeatureConfigurationChangeNotification(
    _In_ PVOID NotificationHandle)
{
    PRTLP_FC_REGISTRATION Registration = NotificationHandle;

    /* The thread pool is already gone during shutdown */
    if (LdrpShutdownInProgress)
        return STATUS_SUCCESS;

    RtlAcquireSRWLockExclusive(&RtlpFcCallbackLock);
    RemoveEntryList(&Registration->Link);
    RtlReleaseSRWLockExclusive(&RtlpFcCallbackLock);

    TpWaitForWork(Registration->Work, TRUE);
    TpReleaseWork(Registration->Work);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Registration);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Applies configuration updates to the runtime table.
 *
 * @param[in] ChangeStamp
 * When set and nonzero, the update fails unless nothing changed since this stamp.
 */
NTSTATUS
NTAPI
RtlSetFeatureConfigurations(
    _Inout_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _In_reads_(ConfigurationCount) PRTL_FEATURE_CONFIGURATION_UPDATE Configurations,
    _In_ SIZE_T ConfigurationCount)
{
    PSYSTEM_FEATURE_CONFIGURATION_UPDATE Request;
    ULONGLONG Bytes;
    NTSTATUS Status;

    if (ConfigurationCount > MAXULONG)
        return STATUS_INVALID_PARAMETER;

    Bytes = (ULONGLONG)ConfigurationCount * sizeof(Request->Updates[0]);
    if ((Bytes > MAXULONG) || (Bytes + FIELD_OFFSET(SYSTEM_FEATURE_CONFIGURATION_UPDATE, Updates) > MAXULONG))
        return STATUS_INTEGER_OVERFLOW;

    Bytes += FIELD_OFFSET(SYSTEM_FEATURE_CONFIGURATION_UPDATE, Updates);
    Request = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)Bytes);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    Request->UpdateType = SystemFeatureConfigurationUpdateTypeUpdate;
    Request->ConfigurationType = ConfigurationType;
    if (ChangeStamp)
        Request->PreviousChangeStamp = *ChangeStamp;
    Request->UpdateCount = (ULONG)ConfigurationCount;
    RtlCopyMemory(Request->Updates, Configurations, ConfigurationCount * sizeof(Request->Updates[0]));

    Status = NtSetSystemInformation(SystemFeatureConfigurationInformation, Request, (ULONG)Bytes);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Request);

    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}

/**
 * @brief
 * Replaces the whole runtime table with one the caller built.
 */
NTSTATUS
NTAPI
RtlOverwriteFeatureConfigurationBuffer(
    _In_opt_ PRTL_FEATURE_CHANGE_STAMP ChangeStamp,
    _In_ RTL_FEATURE_CONFIGURATION_TYPE ConfigurationType,
    _In_reads_bytes_opt_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize)
{
    SYSTEM_FEATURE_CONFIGURATION_UPDATE Request;
    NTSTATUS Status;

    Status = RtlpFcValidateFeatureTable(Buffer, BufferSize);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.UpdateType = SystemFeatureConfigurationUpdateTypeOverwrite;
    Request.ConfigurationType = ConfigurationType;
    if (ChangeStamp)
        Request.PreviousChangeStamp = *ChangeStamp;
    Request.Overwrite.BufferSize = BufferSize;
    Request.Overwrite.Buffer = Buffer;

    Status = NtSetSystemInformation(SystemFeatureConfigurationInformation,
                                    &Request,
                                    RTL_FC_OVERWRITE_REQUEST_SIZE);

    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}

NTSTATUS
NTAPI
RtlSubscribeForFeatureUsageNotification(
    _In_reads_(SubscriptionCount) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS SubscriptionDetails,
    _In_ SIZE_T SubscriptionCount)
{
    return RtlpFcUpdateSubscriptions(SubscriptionDetails, SubscriptionCount, FALSE);
}

NTSTATUS
NTAPI
RtlUnsubscribeFromFeatureUsageNotifications(
    _In_reads_(SubscriptionCount) PRTL_FEATURE_USAGE_SUBSCRIPTION_DETAILS SubscriptionDetails,
    _In_ SIZE_T SubscriptionCount)
{
    return RtlpFcUpdateSubscriptions(SubscriptionDetails, SubscriptionCount, TRUE);
}

/**
 * @brief
 * Returns a feature descriptor with the stored configuration folded in.
 */
ULONG64
NTAPI
RtlGetFeatureToggleConfiguration(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ ULONG64 Descriptor)
{
    return RtlpFtQueryConfiguration(FeatureId, Descriptor);
}

/**
 * @brief
 * Returns a token that changes after every feature configuration change.
 */
ULONG
NTAPI
RtlGetFeatureTogglesChangeToken(VOID)
{
    return (ULONG)RtlpFtChangeToken;
}

/**
 * @brief
 * Reports that wil looked at or used a feature.
 *
 * @param[in] Kind
 * 1 and 2 are checks, reported only for subscribed features. 3 is a use.
 *
 * @remarks Impressions are not recorded, so kind 4 never has anything to report.
 */
ULONG
NTAPI
RtlNotifyFeatureToggleUsage(
    _In_ RTL_FEATURE_ID FeatureId,
    _In_ ULONG64 Descriptor,
    _In_ ULONG Kind)
{
    switch (Kind)
    {
        case 1:
        case 2:
            if (Descriptor & RTLP_FT_HAS_SUBSCRIPTIONS)
                RtlpFtSendUsageNotification(FeatureId, Descriptor);
            break;

        case 3:
            RtlpFtSendUsageNotification(FeatureId, Descriptor);
            break;

        default:
            break;
    }

    return 0;
}

/**
 * @brief
 * Checks whether enterprise controls leave a feature enabled.
 *
 * @return
 * TRUE unless the active enterprise control set lists the feature and the
 * update management group says otherwise.
 */
BOOLEAN
NTAPI
RtlIsFeatureEnabledForEnterprise(
    _In_ RTL_FEATURE_ID FeatureId)
{
    UNICODE_STRING Path = RTL_CONSTANT_STRING(
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\FeatureManagement\\EnterpriseTempControls\\Active");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"ActiveConfig");
    UNICODE_STRING LicenseName = RTL_CONSTANT_STRING(L"UpdatePolicy-UpdateManagementGroup");
    ULONG ActiveConfig = 0;
    ULONG ResultLength = 0;
    ULONG Type = 0;
    ULONG Group = 0;

    if (!NT_SUCCESS(RtlpFcReadRegistryDword(&Path, &ValueName, &ActiveConfig)))
        return TRUE;

    if (!RtlpFcIsListedForEnterprise(RtlpFcEncodeRegistryFeatureId(FeatureId), ActiveConfig))
        return TRUE;

    /* No enterprise policy store is kept, so only the license value decides */
    if (NT_SUCCESS(NtQueryLicenseValue(&LicenseName, &Type, &Group, sizeof(Group), &ResultLength)) &&
        (ResultLength == sizeof(Group)) &&
        (Type == REG_DWORD))
    {
        return Group == 0;
    }

    return TRUE;
}

/* EOF */
