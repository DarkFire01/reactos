/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Notification Facility
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Every state name lives in a scope instance: the system, a session, a user,
 * a process or the machine. Well known, permanent and persistent names are
 * registered in the registry and get an instance the first time they are used.
 * Subscribers queue on the context of their process. User mode drains its
 * queue with NtGetCompleteWnfStateSubscription, kernel subscribers are called
 * from a single work item.
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* DATA ***********************************************************************/

#define TAG_WNF                         ' fnW'

#define EXP_WNF_NAME_VERSION            1
#define EXP_WNF_PERMANENT_DATA          0x400ULL
#define EXP_WNF_SEQUENCE_LIMIT          (1ULL << 53)
#define EXP_WNF_SEQUENCE_BLOCK          100

#define ExpWnfNameLifetime(Name)        ((ULONG)(((Name) >> 4) & 0x3))
#define ExpWnfNameScope(Name)           ((ULONG)(((Name) >> 6) & 0xF))
#define ExpWnfNameHasData(Name)         (((Name) & EXP_WNF_PERMANENT_DATA) != 0)

/* Rights on a state name */
#define EXP_WNF_ACCESS_QUERY            0x0001
#define EXP_WNF_ACCESS_UPDATE           0x0002
#define EXP_WNF_ACCESS_CROSS_SCOPE      0x0010

/* Node type codes */
#define EXP_WNF_NODE_SCOPE_MAP          0x0901
#define EXP_WNF_NODE_SCOPE_INSTANCE     0x0902
#define EXP_WNF_NODE_NAME_INSTANCE      0x0903
#define EXP_WNF_NODE_STATE_DATA         0x0904
#define EXP_WNF_NODE_SUBSCRIPTION       0x0905
#define EXP_WNF_NODE_PROCESS_CONTEXT    0x0906
#define EXP_WNF_NODE_DATA_STORE         0x080A

/* State data of a name that was published empty */
#define EXP_WNF_EMPTY_DATA              ((PWNF_STATE_DATA)(ULONG_PTR)1)
#define ExpWnfHasDataBuffer(Data)       ((ULONG_PTR)(Data) > 1)

typedef NTSTATUS
(NTAPI *PEXP_WNF_CALLBACK)(
    _In_ PVOID Subscription,
    _In_ PCWNF_STATE_NAME StateName,
    _In_ ULONG DeliveredEvents,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext);

typedef struct _WNF_NODE_HEADER
{
    USHORT NodeTypeCode;
    USHORT NodeByteSize;
} WNF_NODE_HEADER, *PWNF_NODE_HEADER;

typedef struct _WNF_LOCK
{
    EX_PUSH_LOCK PushLock;
} WNF_LOCK, *PWNF_LOCK;

typedef struct _WNF_STATE_DATA
{
    WNF_NODE_HEADER Header;
    ULONG AllocatedSize;
    ULONG DataSize;
    ULONG ChangeStamp;
} WNF_STATE_DATA, *PWNF_STATE_DATA;

typedef struct _WNF_STATE_NAME_REGISTRATION
{
    ULONG MaxStateSize;
    PWNF_TYPE_ID TypeId;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
} WNF_STATE_NAME_REGISTRATION, *PWNF_STATE_NAME_REGISTRATION;

typedef struct _WNF_PERMANENT_DATA_STORE
{
    WNF_NODE_HEADER Header;
    WNF_LOCK Lock;
    HANDLE Handle;
    LIST_ENTRY Links;
    ULONG DataScopeType;
    ULONG ScopeInstanceIdSize;
    UCHAR ScopeInstanceId[ANYSIZE_ARRAY];
} WNF_PERMANENT_DATA_STORE, *PWNF_PERMANENT_DATA_STORE;

typedef struct _WNF_SCOPE_INSTANCE
{
    WNF_NODE_HEADER Header;
    EX_RUNDOWN_REF RunRef;
    ULONG DataScope;
    ULONG InstanceIdSize;
    PVOID InstanceIdData;
    LIST_ENTRY ResolverListEntry;
    WNF_LOCK NameSetLock;
    RTL_AVL_TREE NameSet;
    PWNF_PERMANENT_DATA_STORE PermanentDataStore;
    PWNF_PERMANENT_DATA_STORE VolatilePermanentDataStore;
} WNF_SCOPE_INSTANCE, *PWNF_SCOPE_INSTANCE;

typedef struct _WNF_SCOPE_MAP_ENTRY
{
    EX_PUSH_LOCK Lock;
    LIST_ENTRY ListHead;
} WNF_SCOPE_MAP_ENTRY, *PWNF_SCOPE_MAP_ENTRY;

typedef struct _WNF_SCOPE_MAP
{
    WNF_NODE_HEADER Header;
    PWNF_SCOPE_INSTANCE SystemScopeInstance;
    PWNF_SCOPE_INSTANCE MachineScopeInstance;
    PWNF_SCOPE_INSTANCE PhysicalMachineScopeInstance;
    WNF_SCOPE_MAP_ENTRY ByDataScope[WnfDataScopePhysicalMachine + 1];
} WNF_SCOPE_MAP, *PWNF_SCOPE_MAP;

typedef struct _WNF_NAME_INSTANCE
{
    WNF_NODE_HEADER Header;
    EX_RUNDOWN_REF RunRef;
    RTL_BALANCED_NODE TreeLinks;
    ULONGLONG StateName;
    PWNF_SCOPE_INSTANCE ScopeInstance;
    WNF_STATE_NAME_REGISTRATION StateNameInfo;
    WNF_LOCK StateDataLock;
    PWNF_STATE_DATA StateData;
    ULONG CurrentChangeStamp;
    PWNF_PERMANENT_DATA_STORE PermanentDataStore;
    WNF_LOCK StateSubscriptionListLock;
    LIST_ENTRY StateSubscriptionListHead;
    LIST_ENTRY TemporaryNameListEntry;
    PEPROCESS CreatorProcess;
    LONG DataSubscribersCount;
    LONG CurrentDeliveryCount;
} WNF_NAME_INSTANCE, *PWNF_NAME_INSTANCE;

typedef struct _WNF_PROCESS_CONTEXT
{
    WNF_NODE_HEADER Header;
    PEPROCESS Process;
    LIST_ENTRY WnfProcessesListEntry;
    PWNF_SCOPE_INSTANCE ImplicitScopeInstances[3];
    WNF_LOCK TemporaryNamesListLock;
    LIST_ENTRY TemporaryNamesListHead;
    WNF_LOCK ProcessSubscriptionListLock;
    LIST_ENTRY ProcessSubscriptionListHead;
    WNF_LOCK DeliveryPendingListLock;
    LIST_ENTRY DeliveryPendingListHead;
    PKEVENT NotificationEvent;
} WNF_PROCESS_CONTEXT, *PWNF_PROCESS_CONTEXT;

typedef enum _WNF_SUBSCRIPTION_STATE
{
    WNF_SUB_STATE_QUIESCENT,
    WNF_SUB_STATE_READY_TO_DELIVER,
    WNF_SUB_STATE_IN_DELIVERY,
    WNF_SUB_STATE_RETRY
} WNF_SUBSCRIPTION_STATE;

typedef struct _WNF_SUBSCRIPTION
{
    WNF_NODE_HEADER Header;
    EX_RUNDOWN_REF RunRef;
    ULONGLONG SubscriptionId;
    LIST_ENTRY ProcessSubscriptionListEntry;
    PEPROCESS Process;
    PWNF_NAME_INSTANCE NameInstance;
    ULONGLONG StateName;
    LIST_ENTRY StateSubscriptionListEntry;
    PEXP_WNF_CALLBACK CallbackRoutine;
    PVOID CallbackContext;
    ULONG CurrentChangeStamp;
    ULONG SubscribedEventSet;
    LIST_ENTRY PendingSubscriptionListEntry;
    WNF_SUBSCRIPTION_STATE SubscriptionState;
    ULONG SignaledEventSet;
    ULONG InDeliveryEventSet;
    PWNF_PROCESS_CONTEXT ProcessContext;
    PKTHREAD DeliveryThread;
    BOOLEAN FreeAfterDelivery;
} WNF_SUBSCRIPTION, *PWNF_SUBSCRIPTION;

typedef struct _WNF_SILODRIVERSTATE
{
    PWNF_SCOPE_MAP ScopeMap;
    HANDLE PermanentNameStoreRootKey;
    HANDLE PersistentNameStoreRootKey;
    LONGLONG PermanentNameSequenceNumber;
    WNF_LOCK PermanentNameSequenceNumberLock;
    LONGLONG PermanentNameSequenceNumberPool;
    LONGLONG RuntimeNameSequenceNumber;
} WNF_SILODRIVERSTATE, *PWNF_SILODRIVERSTATE;

/* Identity of a scope instance, either explicit or taken from the caller */
typedef struct _EXP_WNF_SCOPE_ID
{
    ULONG Size;
    PVOID Reference;
    union
    {
        ULONG SessionId;
        PEPROCESS Process;
        UCHAR Sid[SECURITY_MAX_SID_SIZE];
    } Id;
} EXP_WNF_SCOPE_ID, *PEXP_WNF_SCOPE_ID;

static GENERIC_MAPPING ExpWnfMapping =
{
    0x00120001,
    0x00000002,
    0x001F0000,
    0x001F0013
};

static WNF_SILODRIVERSTATE ExpWnfHostState;
static HANDLE ExpWnfWellKnownNameStoreRootKey;

static LIST_ENTRY ExpWnfProcessesListHead = { &ExpWnfProcessesListHead, &ExpWnfProcessesListHead };
static EX_PUSH_LOCK ExpWnfProcessesListLock;

static LIST_ENTRY ExpWnfDataStoresListHead = { &ExpWnfDataStoresListHead, &ExpWnfDataStoresListHead };
static EX_PUSH_LOCK ExpWnfDataStoresListLock;

static volatile LONG64 ExpWnfSubscriptionIdCounter;

static
VOID
NTAPI
ExpWnfDispatcherWorker(
    _In_ PVOID Parameter);

/* Kernel subscriptions are called back from this one work item */
static WORK_QUEUE_ITEM ExpWnfDispatcherItem = { { NULL, NULL }, ExpWnfDispatcherWorker, NULL };
static volatile LONG ExpWnfDispatcherState;

static const PCWSTR ExpWnfNameStorePaths[] =
{
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Notifications",
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Notifications",
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\VolatileNotifications"
};

/* SECURITY *******************************************************************/

static
VOID
ExpWnfMapAcl(
    _Inout_ PACL Acl)
{
    PACE_HEADER Ace;
    ULONG Index;

    for (Index = 0; Index < Acl->AceCount; Index++)
    {
        if (!NT_SUCCESS(RtlGetAce(Acl, Index, (PVOID *)&Ace)))
            break;

        /* Label and attribute aces carry no generic rights */
        if (Ace->AceType > SYSTEM_ALARM_CALLBACK_OBJECT_ACE_TYPE)
            continue;

        RtlMapGenericMask((PACCESS_MASK)(Ace + 1), &ExpWnfMapping);
    }
}

/**
 * @brief Turns the generic rights of a descriptor into state name rights.
 */
static
VOID
ExpWnfSpecializeSecurityDescriptor(
    _Inout_ PSECURITY_DESCRIPTOR SecurityDescriptor)
{
    BOOLEAN Present;
    BOOLEAN Defaulted;
    PACL Acl;

    Acl = NULL;
    if (NT_SUCCESS(RtlGetDaclSecurityDescriptor(SecurityDescriptor, &Present, &Acl, &Defaulted)) &&
        Present && Acl)
    {
        ExpWnfMapAcl(Acl);
    }

    Acl = NULL;
    if (NT_SUCCESS(RtlGetSaclSecurityDescriptor(SecurityDescriptor, &Present, &Acl, &Defaulted)) &&
        Present && Acl)
    {
        ExpWnfMapAcl(Acl);
    }
}

static
NTSTATUS
ExpWnfCheckAccess(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ ACCESS_MASK DesiredAccess)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    ACCESS_MASK Granted;
    NTSTATUS Status;

    if (!DesiredAccess)
        return STATUS_SUCCESS;

    SeCaptureSubjectContext(&Subject);
    SeAccessCheck(SecurityDescriptor,
                  &Subject,
                  FALSE,
                  DesiredAccess,
                  0,
                  NULL,
                  &ExpWnfMapping,
                  UserMode,
                  &Granted,
                  &Status);
    SeReleaseSubjectContext(&Subject);
    return Status;
}

static
NTSTATUS
ExpWnfCheckTypeId(
    _In_opt_ PWNF_TYPE_ID Expected,
    _In_opt_ const GUID *Given)
{
    if (!Expected)
        return STATUS_SUCCESS;

    if (!Given || !IsEqualGUID(&Expected->TypeId, Given))
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

/* NAMES **********************************************************************/

static
BOOLEAN
ExpWnfIsValidName(
    _In_ ULONGLONG Name)
{
    ULONG Scope = ExpWnfNameScope(Name);

    if ((Name & 0xF) != EXP_WNF_NAME_VERSION || Scope > WnfDataScopePhysicalMachine)
        return FALSE;

    /* Only system, user and machine names keep their data in the registry */
    if (ExpWnfNameHasData(Name) &&
        Scope != WnfDataScopeSystem &&
        Scope != WnfDataScopeUser &&
        Scope != WnfDataScopeMachine)
    {
        return FALSE;
    }

    return TRUE;
}

static
NTSTATUS
ExpWnfCaptureStateName(
    _In_ PCWNF_STATE_NAME StateName,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PULONGLONG Name)
{
    ULONGLONG External;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(StateName, sizeof(External), sizeof(UCHAR));
            RtlCopyMemory(&External, StateName, sizeof(External));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        RtlCopyMemory(&External, StateName, sizeof(External));
    }

    *Name = External ^ WNF_STATE_KEY;
    return ExpWnfIsValidName(*Name) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

/**
 * @brief Builds the registry value name of a state name, 16 upper case hex digits.
 */
static
VOID
ExpWnfComposeValueName(
    _In_ ULONGLONG Name,
    _Out_writes_(17) PWCHAR Buffer,
    _Out_ PUNICODE_STRING ValueName)
{
    static const WCHAR Digits[] = L"0123456789ABCDEF";
    ULONGLONG External = Name ^ WNF_STATE_KEY;
    ULONG Index;

    for (Index = 0; Index < 16; Index++)
        Buffer[Index] = Digits[(External >> ((15 - Index) * 4)) & 0xF];

    Buffer[16] = UNICODE_NULL;
    ValueName->Buffer = Buffer;
    ValueName->Length = 16 * sizeof(WCHAR);
    ValueName->MaximumLength = 17 * sizeof(WCHAR);
}

/* REGISTRY STORES ************************************************************/

static
NTSTATUS
ExpWnfOpenNameStore(
    _In_ ULONG Lifetime,
    _Out_ PHANDLE Root)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Path;
    HANDLE *Slot;
    HANDLE Handle;
    ACCESS_MASK Access;
    ULONG Options;
    NTSTATUS Status;

    switch (Lifetime)
    {
        case WnfWellKnownStateName:
            Slot = &ExpWnfWellKnownNameStoreRootKey;
            Access = KEY_READ;
            Options = REG_OPTION_NON_VOLATILE;
            break;

        case WnfPermanentStateName:
            Slot = &ExpWnfHostState.PermanentNameStoreRootKey;
            Access = KEY_ALL_ACCESS;
            Options = REG_OPTION_NON_VOLATILE;
            break;

        case WnfPersistentStateName:
            Slot = &ExpWnfHostState.PersistentNameStoreRootKey;
            Access = KEY_ALL_ACCESS;
            Options = REG_OPTION_VOLATILE;
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    if (*Slot)
    {
        *Root = *Slot;
        return STATUS_SUCCESS;
    }

    RtlInitUnicodeString(&Path, ExpWnfNameStorePaths[Lifetime]);
    InitializeObjectAttributes(&Attributes,
                               &Path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = ZwCreateKey(&Handle, Access, &Attributes, 0, NULL, Options, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (InterlockedCompareExchangePointer((PVOID *)Slot, Handle, NULL))
        ZwClose(Handle);

    *Root = *Slot;
    return STATUS_SUCCESS;
}

/**
 * @brief Reads the registration of a non temporary name from its store.
 * @return The registration, freed with ExFreePoolWithTag.
 */
static
NTSTATUS
ExpWnfReadRegistration(
    _In_ ULONGLONG Name,
    _Outptr_ PWNF_STATE_NAME_REGISTRATION *Registration)
{
    PWNF_STATE_NAME_REGISTRATION Entry;
    PKEY_VALUE_PARTIAL_INFORMATION Value;
    UNICODE_STRING ValueName;
    WCHAR NameBuffer[17];
    HANDLE Root;
    ULONG Size;
    ULONG Length;
    ULONG DescriptorLength;
    ULONG Remaining;
    NTSTATUS Status;

    ExpWnfComposeValueName(Name, NameBuffer, &ValueName);
    Status = ExpWnfOpenNameStore(ExpWnfNameLifetime(Name), &Root);
    if (!NT_SUCCESS(Status))
        return Status;

    Size = 256;
    for (;;)
    {
        Entry = ExAllocatePoolWithTag(PagedPool, sizeof(*Entry) + Size, TAG_WNF);
        if (!Entry)
            return STATUS_INSUFFICIENT_RESOURCES;

        Value = (PKEY_VALUE_PARTIAL_INFORMATION)(Entry + 1);
        Status = ZwQueryValueKey(Root, &ValueName, KeyValuePartialInformation, Value, Size, &Length);
        if (Status != STATUS_BUFFER_OVERFLOW && Status != STATUS_BUFFER_TOO_SMALL)
            break;

        ExFreePoolWithTag(Entry, TAG_WNF);
        Size = Length;
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Entry, TAG_WNF);
        return Status;
    }

    if (Value->Type == REG_BINARY &&
        RtlValidRelativeSecurityDescriptor(Value->Data, Value->DataLength, 0))
    {
        ExpWnfSpecializeSecurityDescriptor(Value->Data);
        DescriptorLength = RtlLengthSecurityDescriptor(Value->Data);
        Remaining = Value->DataLength - DescriptorLength;
        if (Remaining >= sizeof(ULONG))
        {
            Entry->SecurityDescriptor = Value->Data;
            RtlCopyMemory(&Entry->MaxStateSize, Value->Data + DescriptorLength, sizeof(ULONG));
            Entry->TypeId = NULL;
            if (Remaining - sizeof(ULONG) >= sizeof(WNF_TYPE_ID))
                Entry->TypeId = (PWNF_TYPE_ID)(Value->Data + DescriptorLength + sizeof(ULONG));

            *Registration = Entry;
            return STATUS_SUCCESS;
        }
    }

    ExFreePoolWithTag(Entry, TAG_WNF);
    return STATUS_UNSUCCESSFUL;
}

static
NTSTATUS
ExpWnfRegisterPermanentName(
    _In_ ULONGLONG Name,
    _In_ PWNF_STATE_NAME_REGISTRATION Registration)
{
    UNICODE_STRING ValueName;
    WCHAR NameBuffer[17];
    HANDLE Root;
    PUCHAR Data;
    ULONG DescriptorLength;
    ULONG Size;
    NTSTATUS Status;

    ExpWnfComposeValueName(Name, NameBuffer, &ValueName);
    Status = ExpWnfOpenNameStore(ExpWnfNameLifetime(Name), &Root);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Descriptor, maximum size and the optional type, back to back */
    DescriptorLength = RtlLengthSecurityDescriptor(Registration->SecurityDescriptor);
    Size = DescriptorLength + sizeof(ULONG);
    if (Registration->TypeId)
        Size += sizeof(WNF_TYPE_ID);

    Data = ExAllocatePoolWithTag(PagedPool, Size, TAG_WNF);
    if (!Data)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Data, Registration->SecurityDescriptor, DescriptorLength);
    RtlCopyMemory(Data + DescriptorLength, &Registration->MaxStateSize, sizeof(ULONG));
    if (Registration->TypeId)
        RtlCopyMemory(Data + DescriptorLength + sizeof(ULONG), Registration->TypeId, sizeof(WNF_TYPE_ID));

    Status = ZwSetValueKey(Root, &ValueName, 0, REG_BINARY, Data, Size);
    ExFreePoolWithTag(Data, TAG_WNF);
    return Status;
}

static
NTSTATUS
ExpWnfDeletePermanentName(
    _In_ ULONGLONG Name)
{
    UNICODE_STRING ValueName;
    WCHAR NameBuffer[17];
    HANDLE Root;
    NTSTATUS Status;

    ExpWnfComposeValueName(Name, NameBuffer, &ValueName);
    Status = ExpWnfOpenNameStore(ExpWnfNameLifetime(Name), &Root);
    if (!NT_SUCCESS(Status))
        return Status;

    return ZwDeleteValueKey(Root, &ValueName);
}

/**
 * @brief Hands out the next permanent name sequence, reserving them in the registry in blocks.
 */
static
NTSTATUS
ExpWnfNextPermanentSequence(
    _Out_ PULONGLONG Sequence)
{
    static UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"SequenceNumber");
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONGLONG) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Value = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    PWNF_SILODRIVERSTATE State = &ExpWnfHostState;
    ULONGLONG Reserved;
    ULONGLONG Next;
    HANDLE Root;
    ULONG Length;
    NTSTATUS Status;

    Status = ExpWnfOpenNameStore(WnfPermanentStateName, &Root);
    if (!NT_SUCCESS(Status))
        return Status;

    ExAcquirePushLockExclusive(&State->PermanentNameSequenceNumberLock.PushLock);

    if (!State->PermanentNameSequenceNumberPool)
    {
        Status = ZwQueryValueKey(Root,
                                 &ValueName,
                                 KeyValuePartialInformation,
                                 Value,
                                 sizeof(Buffer),
                                 &Length);
        if (NT_SUCCESS(Status))
        {
            if (Value->DataLength != sizeof(ULONGLONG))
            {
                Status = STATUS_UNSUCCESSFUL;
                goto Quit;
            }

            RtlCopyMemory(&Reserved, Value->Data, sizeof(Reserved));
            State->PermanentNameSequenceNumber = (LONGLONG)Reserved;
            State->PermanentNameSequenceNumberPool = (LONGLONG)Reserved;
        }
        else if (Status != STATUS_OBJECT_NAME_NOT_FOUND)
        {
            goto Quit;
        }
    }

    do
    {
        Next = (ULONGLONG)++State->PermanentNameSequenceNumber;
    } while (!Next);

    if (Next > (ULONGLONG)State->PermanentNameSequenceNumberPool)
    {
        Reserved = (ULONGLONG)State->PermanentNameSequenceNumberPool + EXP_WNF_SEQUENCE_BLOCK;
        while (Reserved < Next)
            Reserved += EXP_WNF_SEQUENCE_BLOCK;

        Status = ZwSetValueKey(Root, &ValueName, 0, REG_BINARY, &Reserved, sizeof(Reserved));
        if (!NT_SUCCESS(Status))
            goto Quit;

        State->PermanentNameSequenceNumberPool = (LONGLONG)Reserved;
    }

    *Sequence = Next;
    Status = STATUS_SUCCESS;

Quit:
    ExReleasePushLockExclusive(&State->PermanentNameSequenceNumberLock.PushLock);
    return Status;
}

static
NTSTATUS
ExpWnfGenerateStateName(
    _In_ ULONG Lifetime,
    _In_ ULONG Scope,
    _In_ BOOLEAN PersistData,
    _Out_ PULONGLONG Name)
{
    ULONGLONG Sequence;
    NTSTATUS Status;

    if (Lifetime == WnfPersistentStateName || Lifetime == WnfTemporaryStateName)
    {
        do
        {
            Sequence = (ULONGLONG)InterlockedIncrement64(&ExpWnfHostState.RuntimeNameSequenceNumber);
        } while (!Sequence);
    }
    else
    {
        Status = ExpWnfNextPermanentSequence(&Sequence);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Sequence >= EXP_WNF_SEQUENCE_LIMIT)
        return STATUS_UNSUCCESSFUL;

    *Name = (Sequence << 11) |
            (PersistData ? EXP_WNF_PERMANENT_DATA : 0) |
            ((ULONGLONG)Scope << 6) |
            ((ULONGLONG)Lifetime << 4) |
            EXP_WNF_NAME_VERSION;
    return STATUS_SUCCESS;
}

static
NTSTATUS
ExpWnfOpenUserDataStore(
    _In_ PSID Sid,
    _Out_ PHANDLE Handle)
{
    static const WCHAR Prefix[] = L"\\Registry\\User\\";
    static const WCHAR Suffix[] = L"\\Software\\Classes\\NotificationData";
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING SidString;
    UNICODE_STRING Path;
    NTSTATUS Status;

    Status = RtlConvertSidToUnicodeString(&SidString, Sid, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    Path.Length = 0;
    Path.MaximumLength = (USHORT)(sizeof(Prefix) + SidString.Length + sizeof(Suffix));
    Path.Buffer = ExAllocatePoolWithTag(PagedPool, Path.MaximumLength, TAG_WNF);
    if (!Path.Buffer)
    {
        RtlFreeUnicodeString(&SidString);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlAppendUnicodeToString(&Path, Prefix);
    RtlAppendUnicodeStringToString(&Path, &SidString);
    RtlAppendUnicodeToString(&Path, Suffix);
    RtlFreeUnicodeString(&SidString);

    InitializeObjectAttributes(&Attributes,
                               &Path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = ZwCreateKey(Handle, KEY_ALL_ACCESS, &Attributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    ExFreePoolWithTag(Path.Buffer, TAG_WNF);
    return Status;
}

/**
 * @brief Opens the key that holds the data of permanent data names of a scope.
 */
static
NTSTATUS
ExpWnfOpenDataStoreKey(
    _In_ ULONG Scope,
    _In_ ULONG Lifetime,
    _In_opt_ PSID UserSid,
    _Out_ PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING DataKey = RTL_CONSTANT_STRING(L"Data");
    HANDLE Root;
    NTSTATUS Status;

    if (Lifetime == WnfPersistentStateName || Lifetime == WnfTemporaryStateName)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    if (Scope == WnfDataScopeSystem || Scope == WnfDataScopeMachine)
    {
        Status = ExpWnfOpenNameStore(WnfPermanentStateName, &Root);
        if (!NT_SUCCESS(Status))
            return Status;

        InitializeObjectAttributes(&Attributes,
                                   &DataKey,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                   Root,
                                   NULL);
        return ZwCreateKey(Handle, KEY_ALL_ACCESS, &Attributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    }

    if (Scope == WnfDataScopeUser && Lifetime == WnfWellKnownStateName && UserSid)
        return ExpWnfOpenUserDataStore(UserSid, Handle);

    return STATUS_OBJECT_NAME_NOT_FOUND;
}

static
VOID
ExpWnfDestroyDataStore(
    _In_ PWNF_PERMANENT_DATA_STORE Store)
{
    ExAcquirePushLockExclusive(&ExpWnfDataStoresListLock);
    RemoveEntryList(&Store->Links);
    ExReleasePushLockExclusive(&ExpWnfDataStoresListLock);

    if (Store->Handle)
        ZwClose(Store->Handle);

    ExFreePoolWithTag(Store, TAG_WNF);
}

static
NTSTATUS
ExpWnfGetDataStore(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ ULONG Lifetime,
    _Outptr_ PWNF_PERMANENT_DATA_STORE *DataStore)
{
    PWNF_PERMANENT_DATA_STORE *Slot;
    PWNF_PERMANENT_DATA_STORE Store;
    ULONG Size;
    NTSTATUS Status;

    if (Lifetime == WnfPersistentStateName || Lifetime == WnfTemporaryStateName)
        Slot = &Scope->VolatilePermanentDataStore;
    else
        Slot = &Scope->PermanentDataStore;

    if (*Slot)
    {
        *DataStore = *Slot;
        return STATUS_SUCCESS;
    }

    Size = FIELD_OFFSET(WNF_PERMANENT_DATA_STORE, ScopeInstanceId) + Scope->InstanceIdSize;
    Store = ExAllocatePoolZero(PagedPool, Size, TAG_WNF);
    if (!Store)
        return STATUS_INSUFFICIENT_RESOURCES;

    Store->Header.NodeTypeCode = EXP_WNF_NODE_DATA_STORE;
    Store->Header.NodeByteSize = (USHORT)FIELD_OFFSET(WNF_PERMANENT_DATA_STORE, ScopeInstanceId);
    Store->DataScopeType = Scope->DataScope;
    Store->ScopeInstanceIdSize = Scope->InstanceIdSize;
    if (Scope->InstanceIdSize)
        RtlCopyMemory(Store->ScopeInstanceId, Scope->InstanceIdData, Scope->InstanceIdSize);

    Status = ExpWnfOpenDataStoreKey(Scope->DataScope,
                                    Lifetime,
                                    (Scope->DataScope == WnfDataScopeUser) ? (PSID)Store->ScopeInstanceId : NULL,
                                    &Store->Handle);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Store, TAG_WNF);
        return Status;
    }

    ExAcquirePushLockExclusive(&ExpWnfDataStoresListLock);
    InsertTailList(&ExpWnfDataStoresListHead, &Store->Links);
    ExReleasePushLockExclusive(&ExpWnfDataStoresListLock);

    if (InterlockedCompareExchangePointer((PVOID *)Slot, Store, NULL))
        ExpWnfDestroyDataStore(Store);

    *DataStore = *Slot;
    return STATUS_SUCCESS;
}

/**
 * @brief Gets the key handle of a data store. On success the store stays locked shared.
 */
static
NTSTATUS
ExpWnfAcquireDataStoreHandle(
    _In_ PWNF_PERMANENT_DATA_STORE Store,
    _Out_ PHANDLE Handle)
{
    HANDLE NewHandle;
    NTSTATUS Status;

    for (;;)
    {
        ExAcquirePushLockShared(&Store->Lock.PushLock);
        if (Store->Handle)
        {
            *Handle = Store->Handle;
            return STATUS_SUCCESS;
        }
        ExReleasePushLockShared(&Store->Lock.PushLock);

        /* Only user stores lose their handle, when the user hive goes away */
        if (Store->DataScopeType != WnfDataScopeUser)
            return STATUS_OBJECT_NAME_NOT_FOUND;

        Status = ExpWnfOpenUserDataStore((PSID)Store->ScopeInstanceId, &NewHandle);
        if (!NT_SUCCESS(Status))
            return Status;

        ExAcquirePushLockExclusive(&Store->Lock.PushLock);
        if (!Store->Handle)
        {
            Store->Handle = NewHandle;
            NewHandle = NULL;
        }
        ExReleasePushLockExclusive(&Store->Lock.PushLock);

        if (NewHandle)
            ZwClose(NewHandle);
    }
}

static
VOID
ExpWnfReleaseDataStoreHandle(
    _In_ PWNF_PERMANENT_DATA_STORE Store)
{
    ExReleasePushLockShared(&Store->Lock.PushLock);
}

static
NTSTATUS
ExpWnfDeletePermanentStateData(
    _In_opt_ PWNF_SCOPE_INSTANCE Scope,
    _In_ ULONGLONG Name)
{
    PWNF_PERMANENT_DATA_STORE Store;
    UNICODE_STRING ValueName;
    WCHAR NameBuffer[17];
    HANDLE Handle;
    NTSTATUS Status;

    ExpWnfComposeValueName(Name, NameBuffer, &ValueName);

    if (Scope)
    {
        Status = ExpWnfGetDataStore(Scope, ExpWnfNameLifetime(Name), &Store);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = ExpWnfAcquireDataStoreHandle(Store, &Handle);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = ZwDeleteValueKey(Handle, &ValueName);
        ExpWnfReleaseDataStoreHandle(Store);
        return Status;
    }

    /* Without a scope instance only the machine wide store can be reached */
    Status = ExpWnfOpenDataStoreKey(ExpWnfNameScope(Name), ExpWnfNameLifetime(Name), NULL, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwDeleteValueKey(Handle, &ValueName);
    ZwClose(Handle);
    return Status;
}

/* PROCESS CONTEXTS ***********************************************************/

static
PWNF_PROCESS_CONTEXT
ExpWnfFindProcessContext(
    _In_ PEPROCESS Process)
{
    return (PWNF_PROCESS_CONTEXT)ReadPointerAcquire(&Process->WnfContext);
}

static
NTSTATUS
ExpWnfGetProcessContext(
    _In_ PEPROCESS Process,
    _Outptr_ PWNF_PROCESS_CONTEXT *ProcessContext)
{
    PWNF_PROCESS_CONTEXT Context;
    PWNF_PROCESS_CONTEXT Existing;

    Context = ExpWnfFindProcessContext(Process);
    if (Context)
    {
        *ProcessContext = Context;
        return STATUS_SUCCESS;
    }

    Context = ExAllocatePoolZero(PagedPool, sizeof(*Context), TAG_WNF);
    if (!Context)
        return STATUS_INSUFFICIENT_RESOURCES;

    Context->Header.NodeTypeCode = EXP_WNF_NODE_PROCESS_CONTEXT;
    Context->Header.NodeByteSize = sizeof(*Context);
    Context->Process = Process;
    InitializeListHead(&Context->TemporaryNamesListHead);
    InitializeListHead(&Context->ProcessSubscriptionListHead);
    InitializeListHead(&Context->DeliveryPendingListHead);

    ExAcquirePushLockExclusive(&ExpWnfProcessesListLock);
    InsertTailList(&ExpWnfProcessesListHead, &Context->WnfProcessesListEntry);
    ExReleasePushLockExclusive(&ExpWnfProcessesListLock);

    /* Somebody may have raced us here, the first one stays */
    Existing = InterlockedCompareExchangePointer(&Process->WnfContext, Context, NULL);
    if (Existing)
    {
        ExAcquirePushLockExclusive(&ExpWnfProcessesListLock);
        RemoveEntryList(&Context->WnfProcessesListEntry);
        ExReleasePushLockExclusive(&ExpWnfProcessesListLock);
        ExFreePoolWithTag(Context, TAG_WNF);
        Context = Existing;
    }

    *ProcessContext = Context;
    return STATUS_SUCCESS;
}

/* SCOPES *********************************************************************/

static
NTSTATUS
ExpWnfGetScopeMap(
    _Outptr_ PWNF_SCOPE_MAP *ScopeMap)
{
    PWNF_SCOPE_MAP Map;
    ULONG Index;

    if (!ExpWnfHostState.ScopeMap)
    {
        Map = ExAllocatePoolZero(PagedPool, sizeof(*Map), TAG_WNF);
        if (!Map)
            return STATUS_INSUFFICIENT_RESOURCES;

        Map->Header.NodeTypeCode = EXP_WNF_NODE_SCOPE_MAP;
        Map->Header.NodeByteSize = sizeof(*Map);
        for (Index = 0; Index < RTL_NUMBER_OF(Map->ByDataScope); Index++)
            InitializeListHead(&Map->ByDataScope[Index].ListHead);

        if (InterlockedCompareExchangePointer((PVOID *)&ExpWnfHostState.ScopeMap, Map, NULL))
            ExFreePoolWithTag(Map, TAG_WNF);
    }

    *ScopeMap = ExpWnfHostState.ScopeMap;
    return STATUS_SUCCESS;
}

static
PWNF_SCOPE_INSTANCE
ExpWnfFindScopeInstance(
    _In_ PLIST_ENTRY ListHead,
    _In_reads_bytes_(IdSize) const VOID *Id,
    _In_ ULONG IdSize)
{
    PWNF_SCOPE_INSTANCE Instance;
    PLIST_ENTRY Entry;

    for (Entry = ListHead->Flink; Entry != ListHead; Entry = Entry->Flink)
    {
        Instance = CONTAINING_RECORD(Entry, WNF_SCOPE_INSTANCE, ResolverListEntry);
        if (Instance->InstanceIdSize == IdSize &&
            (!IdSize || RtlEqualMemory(Instance->InstanceIdData, Id, IdSize)))
        {
            return Instance;
        }
    }

    return NULL;
}

static
NTSTATUS
ExpWnfAllocateScopeInstance(
    _In_ ULONG Scope,
    _In_reads_bytes_(IdSize) const VOID *Id,
    _In_ ULONG IdSize,
    _Outptr_ PWNF_SCOPE_INSTANCE *ScopeInstance)
{
    PWNF_SCOPE_INSTANCE Instance;

    Instance = ExAllocatePoolZero(PagedPool, sizeof(*Instance) + IdSize, TAG_WNF);
    if (!Instance)
        return STATUS_INSUFFICIENT_RESOURCES;

    Instance->Header.NodeTypeCode = EXP_WNF_NODE_SCOPE_INSTANCE;
    Instance->Header.NodeByteSize = sizeof(*Instance);
    ExInitializeRundownProtection(&Instance->RunRef);
    Instance->DataScope = Scope;
    Instance->InstanceIdSize = IdSize;
    if (IdSize)
    {
        Instance->InstanceIdData = Instance + 1;
        RtlCopyMemory(Instance->InstanceIdData, Id, IdSize);
    }

    *ScopeInstance = Instance;
    return STATUS_SUCCESS;
}

static
BOOLEAN
ExpWnfDeleteNameInstance(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ BOOLEAN RemoveFromTree);

/**
 * @brief Frees a scope instance, with Drain the names it still holds go with it.
 */
static
VOID
ExpWnfFreeScopeInstance(
    _In_ PWNF_SCOPE_INSTANCE Instance,
    _In_ BOOLEAN Drain)
{
    PRTL_BALANCED_NODE Node;
    PRTL_BALANCED_NODE Parent;
    PWNF_NAME_INSTANCE Name;

    if (Drain)
    {
        ExWaitForRundownProtectionRelease(&Instance->RunRef);

        /* Take the tree apart from the leaves up, nobody can look it up any more */
        Node = Instance->NameSet.Root;
        while (Node)
        {
            if (Node->Left)
            {
                Node = Node->Left;
                continue;
            }

            if (Node->Right)
            {
                Node = Node->Right;
                continue;
            }

            Parent = RTL_BALANCED_NODE_GET_PARENT_POINTER(Node);
            if (Parent)
            {
                if (Parent->Left == Node)
                    Parent->Left = NULL;
                else
                    Parent->Right = NULL;
            }

            Name = CONTAINING_RECORD(Node, WNF_NAME_INSTANCE, TreeLinks);
            ExAcquireRundownProtection(&Name->RunRef);
            ExpWnfDeleteNameInstance(Instance, Name, FALSE);
            Node = Parent;
        }
        Instance->NameSet.Root = NULL;
    }

    if (Instance->PermanentDataStore)
        ExpWnfDestroyDataStore(Instance->PermanentDataStore);

    if (Instance->VolatilePermanentDataStore)
        ExpWnfDestroyDataStore(Instance->VolatilePermanentDataStore);

    ExFreePoolWithTag(Instance, TAG_WNF);
}

static
NTSTATUS
ExpWnfQueryUserSid(
    _In_ PEPROCESS Process,
    _In_opt_ PETHREAD Thread,
    _Out_ PEXP_WNF_SCOPE_ID ScopeId,
    _Out_ PBOOLEAN Cacheable)
{
    SECURITY_IMPERSONATION_LEVEL Level;
    PACCESS_TOKEN Token = NULL;
    PTOKEN_USER User;
    BOOLEAN CopyOnOpen;
    BOOLEAN EffectiveOnly;
    BOOLEAN Primary = TRUE;
    ULONG Length;
    NTSTATUS Status;

    if (Thread)
    {
        Token = PsReferenceImpersonationToken(Thread, &CopyOnOpen, &EffectiveOnly, &Level);
        if (Token)
        {
            if (Level < SecurityImpersonation)
            {
                PsDereferenceImpersonationToken(Token);
                return STATUS_BAD_IMPERSONATION_LEVEL;
            }
            Primary = FALSE;
        }
    }

    if (!Token)
        Token = PsReferencePrimaryToken(Process);

    Status = SeQueryInformationToken(Token, TokenUser, (PVOID *)&User);

    if (Primary)
        PsDereferencePrimaryToken(Token);
    else
        PsDereferenceImpersonationToken(Token);

    if (!NT_SUCCESS(Status))
        return Status;

    Length = RtlLengthSid(User->User.Sid);
    if (Length > sizeof(ScopeId->Id.Sid))
    {
        ExFreePool(User);
        return STATUS_INVALID_SID;
    }

    RtlCopyMemory(ScopeId->Id.Sid, User->User.Sid, Length);
    ScopeId->Size = Length;
    ExFreePool(User);

    /* Only the identity of the primary token is stable enough to remember */
    *Cacheable = Primary;
    return STATUS_SUCCESS;
}

/**
 * @brief Gets the identity of the scope the caller is in.
 */
static
NTSTATUS
ExpWnfQueryCurrentScopeId(
    _In_ PEPROCESS Process,
    _In_opt_ PETHREAD Thread,
    _In_ ULONG Scope,
    _Out_ PEXP_WNF_SCOPE_ID ScopeId,
    _Out_ PBOOLEAN Cacheable)
{
    PEPROCESS Source = Process;

    ScopeId->Reference = NULL;
    *Cacheable = TRUE;

    switch (Scope)
    {
        case WnfDataScopeSession:
        case WnfDataScopeProcess:
            /* An attached thread speaks for the process it is attached to */
            if (KeGetCurrentThread()->ApcStateIndex == AttachedApcEnvironment)
            {
                Source = PsGetCurrentProcess();
                *Cacheable = FALSE;
            }

            if (Scope == WnfDataScopeSession)
            {
                ScopeId->Id.SessionId = PsGetProcessSessionId(Source);
                ScopeId->Size = sizeof(ULONG);
            }
            else
            {
                ScopeId->Id.Process = Source;
                ScopeId->Size = sizeof(PEPROCESS);
            }
            return STATUS_SUCCESS;

        case WnfDataScopeUser:
            return ExpWnfQueryUserSid(Process, Thread, ScopeId, Cacheable);

        default:
            ScopeId->Size = 0;
            return STATUS_SUCCESS;
    }
}

/**
 * @brief Finds or makes the scope instance a request lands in.
 * @return The instance with run down protection held.
 */
static
NTSTATUS
ExpWnfResolveScopeInstance(
    _In_ PEPROCESS Process,
    _In_opt_ PETHREAD Thread,
    _In_ ULONG Scope,
    _In_opt_ PEXP_WNF_SCOPE_ID ExplicitId,
    _Outptr_ PWNF_SCOPE_INSTANCE *ScopeInstance)
{
    PWNF_PROCESS_CONTEXT Context;
    PWNF_SCOPE_MAP_ENTRY MapEntry;
    PWNF_SCOPE_INSTANCE *Cache;
    PWNF_SCOPE_INSTANCE Instance;
    PWNF_SCOPE_INSTANCE New;
    PEXP_WNF_SCOPE_ID Id;
    EXP_WNF_SCOPE_ID CurrentId;
    PWNF_SCOPE_MAP Map;
    BOOLEAN Cacheable;
    BOOLEAN Fixed = FALSE;
    NTSTATUS Status;

    Status = ExpWnfGetScopeMap(&Map);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ExpWnfGetProcessContext(Process, &Context);
    if (!NT_SUCCESS(Status))
        return Status;

    switch (Scope)
    {
        case WnfDataScopeSystem:
            Cache = &Map->SystemScopeInstance;
            Fixed = TRUE;
            break;

        case WnfDataScopeMachine:
            Cache = &Map->MachineScopeInstance;
            Fixed = TRUE;
            break;

        case WnfDataScopePhysicalMachine:
            Cache = &Map->PhysicalMachineScopeInstance;
            Fixed = TRUE;
            break;

        default:
            Cache = &Context->ImplicitScopeInstances[Scope - 1];
            break;
    }

    /* Fast path for the scopes the caller was already placed in */
    Instance = *Cache;
    if (Instance && (Fixed || (!ExplicitId && !Thread)))
    {
        if (!ExAcquireRundownProtection(&Instance->RunRef))
            return STATUS_OBJECT_NAME_NOT_FOUND;

        *ScopeInstance = Instance;
        return STATUS_SUCCESS;
    }

    if (Fixed)
    {
        CurrentId.Size = 0;
        Id = &CurrentId;
        Cacheable = TRUE;
    }
    else if (ExplicitId)
    {
        Id = ExplicitId;
        Cacheable = FALSE;
    }
    else
    {
        Status = ExpWnfQueryCurrentScopeId(Process, Thread, Scope, &CurrentId, &Cacheable);
        if (!NT_SUCCESS(Status))
            return Status;
        Id = &CurrentId;
    }

    MapEntry = &Map->ByDataScope[Scope];

    ExAcquirePushLockShared(&MapEntry->Lock);
    Instance = ExpWnfFindScopeInstance(&MapEntry->ListHead, &Id->Id, Id->Size);
    if (Instance && !ExAcquireRundownProtection(&Instance->RunRef))
        Instance = NULL;
    ExReleasePushLockShared(&MapEntry->Lock);

    if (!Instance)
    {
        Status = ExpWnfAllocateScopeInstance(Scope, &Id->Id, Id->Size, &New);
        if (!NT_SUCCESS(Status))
            return Status;

        ExAcquirePushLockExclusive(&MapEntry->Lock);
        Instance = ExpWnfFindScopeInstance(&MapEntry->ListHead, &Id->Id, Id->Size);
        if (Instance)
        {
            if (!ExAcquireRundownProtection(&Instance->RunRef))
                Instance = NULL;
        }
        else
        {
            ExAcquireRundownProtection(&New->RunRef);
            InsertHeadList(&MapEntry->ListHead, &New->ResolverListEntry);
            Instance = New;
            New = NULL;
        }
        ExReleasePushLockExclusive(&MapEntry->Lock);

        if (New)
            ExpWnfFreeScopeInstance(New, FALSE);

        if (!Instance)
            return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    if (Cacheable)
        InterlockedCompareExchangePointer((PVOID *)Cache, Instance, NULL);

    *ScopeInstance = Instance;
    return STATUS_SUCCESS;
}

static
VOID
ExpWnfDeleteScopeById(
    _In_ ULONG Scope,
    _In_reads_bytes_(IdSize) const VOID *Id,
    _In_ ULONG IdSize)
{
    PWNF_PROCESS_CONTEXT Context;
    PWNF_SCOPE_MAP_ENTRY MapEntry;
    PWNF_SCOPE_INSTANCE Instance;
    PWNF_SCOPE_MAP Map = ExpWnfHostState.ScopeMap;
    PLIST_ENTRY Entry;

    if (!Map)
        return;

    MapEntry = &Map->ByDataScope[Scope];
    ExAcquirePushLockExclusive(&MapEntry->Lock);
    Instance = ExpWnfFindScopeInstance(&MapEntry->ListHead, Id, IdSize);
    if (Instance)
        RemoveEntryList(&Instance->ResolverListEntry);
    ExReleasePushLockExclusive(&MapEntry->Lock);

    if (!Instance)
        return;

    /* Forget it in the caches of the processes that were placed in it */
    ExAcquirePushLockShared(&ExpWnfProcessesListLock);
    for (Entry = ExpWnfProcessesListHead.Flink; Entry != &ExpWnfProcessesListHead; Entry = Entry->Flink)
    {
        Context = CONTAINING_RECORD(Entry, WNF_PROCESS_CONTEXT, WnfProcessesListEntry);
        InterlockedCompareExchangePointer((PVOID *)&Context->ImplicitScopeInstances[Scope - 1], NULL, Instance);
    }
    ExReleasePushLockShared(&ExpWnfProcessesListLock);

    ExpWnfFreeScopeInstance(Instance, TRUE);
}

/* NAME INSTANCES *************************************************************/

/**
 * @brief Looks a name up in a scope.
 * @return The instance with run down protection held, or NULL.
 */
static
PWNF_NAME_INSTANCE
ExpWnfLookupNameInstance(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ ULONGLONG Name)
{
    PWNF_NAME_INSTANCE Instance = NULL;
    PRTL_BALANCED_NODE Node;

    ExAcquirePushLockShared(&Scope->NameSetLock.PushLock);
    Node = Scope->NameSet.Root;
    while (Node)
    {
        Instance = CONTAINING_RECORD(Node, WNF_NAME_INSTANCE, TreeLinks);
        if (Name == Instance->StateName)
            break;

        Node = (Name < Instance->StateName) ? Node->Left : Node->Right;
    }

    if (!Node || !ExAcquireRundownProtection(&Instance->RunRef))
        Instance = NULL;
    ExReleasePushLockShared(&Scope->NameSetLock.PushLock);

    return Instance;
}

static
PWNF_STATE_DATA
ExpWnfAllocateStateData(
    _In_ ULONG Size,
    _In_ BOOLEAN ChargeQuota)
{
    PWNF_STATE_DATA Data;

    if (ChargeQuota)
    {
        Data = ExAllocatePoolWithQuotaTag(PagedPool | POOL_QUOTA_FAIL_INSTEAD_OF_RAISE,
                                          sizeof(*Data) + Size,
                                          TAG_WNF);
    }
    else
    {
        Data = ExAllocatePoolWithTag(PagedPool, sizeof(*Data) + Size, TAG_WNF);
    }

    if (Data)
    {
        Data->Header.NodeTypeCode = EXP_WNF_NODE_STATE_DATA;
        Data->Header.NodeByteSize = sizeof(*Data);
        Data->AllocatedSize = Size;
        Data->DataSize = 0;
        Data->ChangeStamp = 0;
    }

    return Data;
}

/**
 * @brief Loads the stored data of a permanent data name.
 */
static
NTSTATUS
ExpWnfPopulateStateData(
    _Inout_ PWNF_NAME_INSTANCE Instance)
{
    PKEY_VALUE_PARTIAL_INFORMATION Value;
    PWNF_STATE_DATA Data;
    UNICODE_STRING ValueName;
    WCHAR NameBuffer[17];
    HANDLE Handle;
    ULONG Size;
    ULONG Length;
    ULONG DataSize;
    NTSTATUS Status;

    if (Instance->StateData || !Instance->PermanentDataStore)
        return STATUS_SUCCESS;

    ExpWnfComposeValueName(Instance->StateName, NameBuffer, &ValueName);
    Size = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG) + Instance->StateNameInfo.MaxStateSize;

    for (;;)
    {
        Value = ExAllocatePoolWithTag(PagedPool, Size, TAG_WNF);
        if (!Value)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = ExpWnfAcquireDataStoreHandle(Instance->PermanentDataStore, &Handle);
        if (NT_SUCCESS(Status))
        {
            Status = ZwQueryValueKey(Handle, &ValueName, KeyValuePartialInformation, Value, Size, &Length);
            ExpWnfReleaseDataStoreHandle(Instance->PermanentDataStore);
        }

        if (Status != STATUS_BUFFER_OVERFLOW && Status != STATUS_BUFFER_TOO_SMALL)
            break;

        ExFreePoolWithTag(Value, TAG_WNF);
        Size = Length;
    }

    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        /* Nothing was stored yet, the name starts out empty at stamp zero */
        ExFreePoolWithTag(Value, TAG_WNF);
        Data = ExpWnfAllocateStateData(Instance->StateNameInfo.MaxStateSize, FALSE);
        if (!Data)
            return STATUS_INSUFFICIENT_RESOURCES;

        Instance->StateData = Data;
        Instance->CurrentChangeStamp = 0;
        return STATUS_SUCCESS;
    }

    if (NT_SUCCESS(Status) && (Value->Type != REG_BINARY || Value->DataLength < sizeof(ULONG)))
        Status = STATUS_UNSUCCESSFUL;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Value, TAG_WNF);
        return Status;
    }

    /* The value is the change stamp followed by the data */
    DataSize = Value->DataLength - sizeof(ULONG);
    Data = ExpWnfAllocateStateData(max(DataSize, Instance->StateNameInfo.MaxStateSize), FALSE);
    if (!Data)
    {
        ExFreePoolWithTag(Value, TAG_WNF);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(&Data->ChangeStamp, Value->Data, sizeof(ULONG));
    RtlCopyMemory(Data + 1, Value->Data + sizeof(ULONG), DataSize);
    Data->DataSize = DataSize;
    ExFreePoolWithTag(Value, TAG_WNF);

    Instance->StateData = Data;
    Instance->CurrentChangeStamp = Data->ChangeStamp;
    return STATUS_SUCCESS;
}

static
VOID
ExpWnfDeleteStateData(
    _In_ PWNF_NAME_INSTANCE Instance)
{
    PWNF_STATE_DATA Data;

    ExAcquirePushLockExclusive(&Instance->StateDataLock.PushLock);
    Data = Instance->StateData;
    Instance->StateData = NULL;
    ExReleasePushLockExclusive(&Instance->StateDataLock.PushLock);

    if (ExpWnfHasDataBuffer(Data))
        ExFreePoolWithTag(Data, TAG_WNF);
}

static
VOID
ExpWnfFreeNameInstance(
    _In_ PWNF_NAME_INSTANCE Instance)
{
    ExpWnfDeleteStateData(Instance);
    ObDereferenceSecurityDescriptor(Instance->StateNameInfo.SecurityDescriptor, 1);
    ExFreePoolWithTag(Instance, TAG_WNF);
}

/**
 * @brief Makes the instance of a name in a scope, or returns the one already there.
 * @return The instance with run down protection held.
 */
static
NTSTATUS
ExpWnfCreateNameInstance(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ ULONGLONG Name,
    _In_ PWNF_STATE_NAME_REGISTRATION Registration,
    _In_ PEPROCESS Creator,
    _Outptr_ PWNF_NAME_INSTANCE *NameInstance)
{
    PWNF_PROCESS_CONTEXT CreatorContext = NULL;
    PWNF_NAME_INSTANCE Instance;
    PWNF_NAME_INSTANCE Existing;
    PRTL_BALANCED_NODE Parent;
    PRTL_BALANCED_NODE Node;
    BOOLEAN Temporary;
    BOOLEAN Right;
    ULONG Size;
    NTSTATUS Status;

    Temporary = (ExpWnfNameLifetime(Name) == WnfTemporaryStateName);
    Size = sizeof(*Instance);
    if (Registration->TypeId)
        Size += sizeof(WNF_TYPE_ID);

    /* Temporary names are paid for by the process that made them */
    if (Temporary && Creator != PsInitialSystemProcess)
        Instance = ExAllocatePoolWithQuotaTag(PagedPool | POOL_QUOTA_FAIL_INSTEAD_OF_RAISE, Size, TAG_WNF);
    else
        Instance = ExAllocatePoolWithTag(PagedPool, Size, TAG_WNF);

    if (!Instance)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Instance, sizeof(*Instance));
    Instance->Header.NodeTypeCode = EXP_WNF_NODE_NAME_INSTANCE;
    Instance->Header.NodeByteSize = sizeof(*Instance);
    ExInitializeRundownProtection(&Instance->RunRef);
    Instance->StateName = Name;
    Instance->ScopeInstance = Scope;
    Instance->StateNameInfo.MaxStateSize = Registration->MaxStateSize;
    if (Registration->TypeId)
    {
        Instance->StateNameInfo.TypeId = (PWNF_TYPE_ID)(Instance + 1);
        *Instance->StateNameInfo.TypeId = *Registration->TypeId;
    }
    InitializeListHead(&Instance->StateSubscriptionListHead);
    InitializeListHead(&Instance->TemporaryNameListEntry);

    if (!NT_SUCCESS(ObLogSecurityDescriptor(Registration->SecurityDescriptor,
                                            &Instance->StateNameInfo.SecurityDescriptor,
                                            1)))
    {
        ExFreePoolWithTag(Instance, TAG_WNF);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (ExpWnfNameHasData(Name) &&
        !NT_SUCCESS(ExpWnfGetDataStore(Scope, ExpWnfNameLifetime(Name), &Instance->PermanentDataStore)))
    {
        ExpWnfFreeNameInstance(Instance);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = ExpWnfPopulateStateData(Instance);
    if (NT_SUCCESS(Status) && Temporary)
        Status = ExpWnfGetProcessContext(Creator, &CreatorContext);

    if (!NT_SUCCESS(Status))
    {
        ExpWnfFreeNameInstance(Instance);
        return Status;
    }

    ExAcquirePushLockExclusive(&Scope->NameSetLock.PushLock);

    Existing = NULL;
    Parent = NULL;
    Right = FALSE;
    Node = Scope->NameSet.Root;
    while (Node)
    {
        Existing = CONTAINING_RECORD(Node, WNF_NAME_INSTANCE, TreeLinks);
        if (Name == Existing->StateName)
            break;

        Parent = Node;
        Right = (Name > Existing->StateName);
        Node = Right ? Node->Right : Node->Left;
        Existing = NULL;
    }

    if (Existing)
    {
        /* Lost the race, hand out the winner */
        if (!ExAcquireRundownProtection(&Existing->RunRef))
            Existing = NULL;
        ExReleasePushLockExclusive(&Scope->NameSetLock.PushLock);

        ExpWnfFreeNameInstance(Instance);
        if (!Existing)
            return STATUS_OBJECT_NAME_NOT_FOUND;

        *NameInstance = Existing;
        return STATUS_SUCCESS;
    }

    ExAcquireRundownProtection(&Instance->RunRef);
    RtlAvlInsertNodeEx(&Scope->NameSet, Parent, Right, &Instance->TreeLinks);

    if (Temporary)
    {
        Instance->CreatorProcess = Creator;
        ExAcquirePushLockExclusive(&CreatorContext->TemporaryNamesListLock.PushLock);
        InsertTailList(&CreatorContext->TemporaryNamesListHead, &Instance->TemporaryNameListEntry);
        ExReleasePushLockExclusive(&CreatorContext->TemporaryNamesListLock.PushLock);
    }

    ExReleasePushLockExclusive(&Scope->NameSetLock.PushLock);

    *NameInstance = Instance;
    return STATUS_SUCCESS;
}

/**
 * @brief Tears a name instance down. Uses up the run down reference of the caller.
 * @return FALSE if somebody else got to delete it first.
 */
static
BOOLEAN
ExpWnfDeleteNameInstance(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ BOOLEAN RemoveFromTree)
{
    PWNF_PROCESS_CONTEXT Context;
    PWNF_SUBSCRIPTION Subscription;

    ExAcquirePushLockExclusive(&Scope->NameSetLock.PushLock);
    ExAcquirePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
    if (!Instance->ScopeInstance)
    {
        ExReleasePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
        ExReleasePushLockExclusive(&Scope->NameSetLock.PushLock);
        ExReleaseRundownProtection(&Instance->RunRef);
        return FALSE;
    }

    if (RemoveFromTree)
        RtlAvlRemoveNode(&Scope->NameSet, &Instance->TreeLinks);
    Instance->ScopeInstance = NULL;
    ExReleasePushLockExclusive(&Scope->NameSetLock.PushLock);

    /* Subscriptions stay with their process, they only lose the name */
    while (!IsListEmpty(&Instance->StateSubscriptionListHead))
    {
        Subscription = CONTAINING_RECORD(Instance->StateSubscriptionListHead.Flink,
                                         WNF_SUBSCRIPTION,
                                         StateSubscriptionListEntry);
        Context = Subscription->ProcessContext;
        ExAcquireRundownProtection(&Subscription->RunRef);
        ExReleasePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);

        ExAcquirePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);
        ExAcquirePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
        if (Subscription->NameInstance)
        {
            RemoveEntryList(&Subscription->StateSubscriptionListEntry);
            Subscription->NameInstance = NULL;
        }
        ExReleasePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);
        ExReleaseRundownProtection(&Subscription->RunRef);
    }
    ExReleasePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);

    if (Instance->CreatorProcess)
    {
        Context = ExpWnfFindProcessContext(Instance->CreatorProcess);
        if (Context)
        {
            ExAcquirePushLockExclusive(&Context->TemporaryNamesListLock.PushLock);
            RemoveEntryList(&Instance->TemporaryNameListEntry);
            Instance->CreatorProcess = NULL;
            ExReleasePushLockExclusive(&Context->TemporaryNamesListLock.PushLock);
        }
    }

    ExReleaseRundownProtection(&Instance->RunRef);
    ExWaitForRundownProtectionRelease(&Instance->RunRef);

    ExpWnfFreeNameInstance(Instance);
    return TRUE;
}

/* STATE DATA *****************************************************************/

/**
 * @brief Copies the data of a name out. The outputs may be probed user memory.
 * @return STATUS_BUFFER_TOO_SMALL when the data does not fit, the size and stamp are still set.
 */
static
NTSTATUS
ExpWnfReadStateData(
    _In_ PWNF_NAME_INSTANCE Instance,
    _Out_ PULONG ChangeStamp,
    _Out_writes_bytes_opt_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize,
    _Out_ PULONG DataSize)
{
    PWNF_STATE_DATA Data;
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquirePushLockShared(&Instance->StateDataLock.PushLock);
    _SEH2_TRY
    {
        Data = Instance->StateData;
        if (!Data)
        {
            *ChangeStamp = 0;
            *DataSize = 0;
        }
        else if (Data == EXP_WNF_EMPTY_DATA)
        {
            *ChangeStamp = Instance->CurrentChangeStamp;
            *DataSize = 0;
        }
        else
        {
            *ChangeStamp = Data->ChangeStamp;
            *DataSize = Data->DataSize;
            if (BufferSize < Data->DataSize)
                Status = STATUS_BUFFER_TOO_SMALL;
            else
                RtlCopyMemory(Buffer, Data + 1, Data->DataSize);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ExReleasePushLockShared(&Instance->StateDataLock.PushLock);

    return Status;
}

/**
 * @brief Allocates a data buffer, charged to the process that made a temporary name.
 */
static
NTSTATUS
ExpWnfAllocateNameData(
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ ULONG Size,
    _Outptr_ PWNF_STATE_DATA *StateData)
{
    KAPC_STATE ApcState;
    PEPROCESS Creator;
    BOOLEAN Attached = FALSE;

    Creator = Instance->CreatorProcess;
    if (ExpWnfNameLifetime(Instance->StateName) != WnfTemporaryStateName || Creator == PsInitialSystemProcess)
    {
        *StateData = ExpWnfAllocateStateData(Size, FALSE);
    }
    else
    {
        if (!Creator)
            return STATUS_OBJECT_NAME_NOT_FOUND;

        if (Creator != PsGetCurrentProcess())
        {
            KeStackAttachProcess(&Creator->Pcb, &ApcState);
            Attached = TRUE;
        }

        *StateData = ExpWnfAllocateStateData(Size, TRUE);

        if (Attached)
            KeUnstackDetachProcess(&ApcState);
    }

    return *StateData ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
NTSTATUS
ExpWnfWriteStateData(
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length,
    _In_ ULONG MatchingChangeStamp,
    _In_ BOOLEAN CheckStamp)
{
    PWNF_STATE_DATA Target;
    PWNF_STATE_DATA New = NULL;
    PWNF_STATE_DATA Old = NULL;
    UNICODE_STRING ValueName;
    WCHAR NameBuffer[17];
    HANDLE Handle;
    ULONG Stamp;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Instance->PermanentDataStore)
        ExpWnfComposeValueName(Instance->StateName, NameBuffer, &ValueName);

    ExAcquirePushLockExclusive(&Instance->StateDataLock.PushLock);

    for (;;)
    {
        if (CheckStamp &&
            (Instance->StateData ? Instance->CurrentChangeStamp : 0) != MatchingChangeStamp)
        {
            ExReleasePushLockExclusive(&Instance->StateDataLock.PushLock);
            if (New)
                ExFreePoolWithTag(New, TAG_WNF);
            return STATUS_UNSUCCESSFUL;
        }

        Target = ExpWnfHasDataBuffer(Instance->StateData) ? Instance->StateData : NULL;
        if (Target && Target->AllocatedSize < Length)
            Target = NULL;

        if (Target || New || (!Instance->PermanentDataStore && !Length))
            break;

        /* A bigger buffer is needed, get it without the lock held */
        ExReleasePushLockExclusive(&Instance->StateDataLock.PushLock);
        Status = ExpWnfAllocateNameData(Instance, Length, &New);
        if (!NT_SUCCESS(Status))
            return Status;
        ExAcquirePushLockExclusive(&Instance->StateDataLock.PushLock);
    }

    if (!Target)
        Target = New;

    Stamp = Instance->CurrentChangeStamp + 1;
    if (!Stamp)
        Stamp = 1;

    if (!Target)
    {
        /* Published empty and nothing to keep */
        Old = Instance->StateData;
        Instance->StateData = EXP_WNF_EMPTY_DATA;
        Instance->CurrentChangeStamp = Stamp;
        goto Quit;
    }

    if (Length)
    {
        /* The source may be a probed user buffer */
        _SEH2_TRY
        {
            RtlCopyMemory(Target + 1, Buffer, Length);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
            goto Quit;
    }
    Target->DataSize = Length;
    Target->ChangeStamp = Stamp;

    if (Instance->PermanentDataStore)
    {
        Status = ExpWnfAcquireDataStoreHandle(Instance->PermanentDataStore, &Handle);
        if (NT_SUCCESS(Status))
        {
            /* The stored value starts with the stamp */
            Status = ZwSetValueKey(Handle,
                                   &ValueName,
                                   0,
                                   REG_BINARY,
                                   &Target->ChangeStamp,
                                   Length + sizeof(ULONG));
            ExpWnfReleaseDataStoreHandle(Instance->PermanentDataStore);
        }

        if (!NT_SUCCESS(Status))
        {
            Old = Instance->StateData;
            Instance->StateData = NULL;
            goto Quit;
        }
    }

    if (Target == New)
    {
        Old = Instance->StateData;
        Instance->StateData = New;
        New = NULL;
    }
    Instance->CurrentChangeStamp = Stamp;

Quit:
    ExReleasePushLockExclusive(&Instance->StateDataLock.PushLock);

    if (ExpWnfHasDataBuffer(Old))
        ExFreePoolWithTag(Old, TAG_WNF);
    if (New)
        ExFreePoolWithTag(New, TAG_WNF);

    return Status;
}

/* NOTIFICATIONS **************************************************************/

static
VOID
ExpWnfDispatchKernelSubscriptions(VOID);

/**
 * @brief Runs kernel callbacks on this thread, or hands them to the work item.
 */
static
VOID
ExpWnfStartKernelDispatcher(
    _In_ BOOLEAN Inline)
{
    if (Inline)
    {
        ExpWnfDispatchKernelSubscriptions();
        return;
    }

    InterlockedOr(&ExpWnfDispatcherState, 2);
    if (InterlockedCompareExchange(&ExpWnfDispatcherState, 3, 2) == 2)
        ExQueueWorkItem(&ExpWnfDispatcherItem, DelayedWorkQueue);
}

/**
 * @brief Marks events on a subscription. The pending list lock of its process must be held.
 * @return TRUE if the process of the subscription should be woken.
 */
static
BOOLEAN
ExpWnfSignalSubscription(
    _Inout_ PWNF_SUBSCRIPTION Subscription,
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ ULONG Events)
{
    PWNF_PROCESS_CONTEXT Context = Subscription->ProcessContext;
    BOOLEAN Wake = FALSE;
    ULONG Signal;

    Signal = Subscription->SubscribedEventSet & Events;
    if ((Signal & WNF_EVENT_QUIESCENT) && Instance->CurrentDeliveryCount)
        Signal &= ~WNF_EVENT_QUIESCENT;

    if (!Signal)
        return FALSE;

    switch (Subscription->SubscriptionState)
    {
        case WNF_SUB_STATE_QUIESCENT:
            InsertTailList(&Context->DeliveryPendingListHead, &Subscription->PendingSubscriptionListEntry);
            Subscription->SubscriptionState = WNF_SUB_STATE_READY_TO_DELIVER;
            Wake = TRUE;
            break;

        case WNF_SUB_STATE_RETRY:
            Subscription->SubscriptionState = WNF_SUB_STATE_READY_TO_DELIVER;
            Wake = TRUE;
            break;

        default:
            break;
    }

    /* A data delivery starts, the name is no longer quiescent */
    if (!((Subscription->SignaledEventSet | Subscription->InDeliveryEventSet) & WNF_EVENT_DATA_CHANGED) &&
        (Signal & WNF_EVENT_DATA_CHANGED))
    {
        InterlockedIncrement(&Instance->CurrentDeliveryCount);
        Signal &= ~WNF_EVENT_QUIESCENT;
    }

    Subscription->SignaledEventSet = Subscription->SubscribedEventSet &
                                     (Subscription->SignaledEventSet | Signal);
    return Wake;
}

static
VOID
ExpWnfWakeProcess(
    _In_ PEPROCESS Process,
    _In_ PWNF_PROCESS_CONTEXT Context,
    _Inout_ PBOOLEAN KernelPending)
{
    if (Process == PsInitialSystemProcess)
        *KernelPending = TRUE;
    else if (Context->NotificationEvent)
        KeSetEvent(Context->NotificationEvent, EVENT_INCREMENT, FALSE);
}

/**
 * @brief Signals events to every subscriber of a name.
 */
static
VOID
ExpWnfNotifyNameSubscribers(
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ ULONG Events,
    _In_ BOOLEAN WakeKernel,
    _In_ BOOLEAN Inline)
{
    PWNF_SUBSCRIPTION Subscription;
    PWNF_PROCESS_CONTEXT Context;
    PLIST_ENTRY Entry;
    PEPROCESS Process;
    BOOLEAN NoDataSubscribers = TRUE;
    BOOLEAN KernelPending = FALSE;
    BOOLEAN Wake;

    ExAcquirePushLockShared(&Instance->StateSubscriptionListLock.PushLock);
    for (Entry = Instance->StateSubscriptionListHead.Flink;
         Entry != &Instance->StateSubscriptionListHead;
         Entry = Entry->Flink)
    {
        Subscription = CONTAINING_RECORD(Entry, WNF_SUBSCRIPTION, StateSubscriptionListEntry);
        if (Subscription->SubscribedEventSet & WNF_EVENT_DATA_CHANGED)
            NoDataSubscribers = FALSE;

        Process = Subscription->Process;
        if (!Process)
            continue;

        Context = Subscription->ProcessContext;
        ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
        Wake = ExpWnfSignalSubscription(Subscription, Instance, Events);
        ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

        if (Wake)
            ExpWnfWakeProcess(Process, Context, &KernelPending);
    }
    ExReleasePushLockShared(&Instance->StateSubscriptionListLock.PushLock);

    /* Nobody waits for the data, so the name is quiescent right away */
    if (NoDataSubscribers && (Events & WNF_EVENT_DATA_CHANGED))
        ExpWnfNotifyNameSubscribers(Instance, WNF_EVENT_QUIESCENT, WakeKernel && !KernelPending, Inline);

    if (KernelPending && WakeKernel)
        ExpWnfStartKernelDispatcher(Inline);
}

/**
 * @brief Signals events to a single subscription of a name.
 */
static
VOID
ExpWnfNotifySubscription(
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ PWNF_SUBSCRIPTION Subscription,
    _In_ ULONG Events,
    _In_ BOOLEAN Inline)
{
    PWNF_PROCESS_CONTEXT Context = Subscription->ProcessContext;
    PEPROCESS Process = NULL;
    BOOLEAN KernelPending = FALSE;
    BOOLEAN Wake = FALSE;

    ExAcquirePushLockShared(&Instance->StateSubscriptionListLock.PushLock);
    if (Subscription->NameInstance && Subscription->Process)
    {
        Process = Subscription->Process;
        ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
        Wake = ExpWnfSignalSubscription(Subscription, Instance, Events);
        ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
    }
    ExReleasePushLockShared(&Instance->StateSubscriptionListLock.PushLock);

    if (Wake)
    {
        ExpWnfWakeProcess(Process, Context, &KernelPending);
        if (KernelPending)
            ExpWnfStartKernelDispatcher(Inline);
    }
}

/**
 * @brief Calls back every kernel subscription that has events pending.
 */
static
VOID
ExpWnfDispatchKernelSubscriptions(VOID)
{
    PWNF_PROCESS_CONTEXT Context;
    PWNF_SUBSCRIPTION Subscription;
    PWNF_NAME_INSTANCE Instance;
    PEXP_WNF_CALLBACK Callback;
    PCWNF_TYPE_ID TypeId;
    ULONGLONG ExternalName;
    ULONG Events;
    ULONG DataSignaled;
    ULONG Stamp;
    BOOLEAN Free;

    Context = ExpWnfFindProcessContext(PsInitialSystemProcess);
    if (!Context)
        return;

    ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
    while (!IsListEmpty(&Context->DeliveryPendingListHead))
    {
        Subscription = CONTAINING_RECORD(Context->DeliveryPendingListHead.Flink,
                                         WNF_SUBSCRIPTION,
                                         PendingSubscriptionListEntry);
        ExAcquireRundownProtection(&Subscription->RunRef);
        Subscription->SubscriptionState = WNF_SUB_STATE_IN_DELIVERY;
        RemoveEntryList(&Subscription->PendingSubscriptionListEntry);

        for (;;)
        {
            Events = Subscription->SignaledEventSet;
            Subscription->SignaledEventSet = 0;
            ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

            ExAcquirePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
            Instance = Subscription->NameInstance;
            if (Instance && !ExAcquireRundownProtection(&Instance->RunRef))
                Instance = NULL;
            ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);

            DataSignaled = Events & WNF_EVENT_DATA_CHANGED;
            Stamp = 0;
            if (!Instance)
            {
                Events &= ~WNF_EVENT_DATA_CHANGED;
            }
            else if (DataSignaled)
            {
                /* Only stamps the subscriber has not seen yet get delivered */
                Stamp = Instance->CurrentChangeStamp;
                if (Stamp <= Subscription->CurrentChangeStamp)
                {
                    Events &= ~WNF_EVENT_DATA_CHANGED;
                    Stamp = 0;
                }
                else
                {
                    Subscription->CurrentChangeStamp = Stamp;
                }
            }

            if (Events && Subscription->Process)
            {
                ExternalName = Subscription->StateName ^ WNF_STATE_KEY;
                TypeId = Instance ? Instance->StateNameInfo.TypeId : NULL;
                Callback = Subscription->CallbackRoutine;

                Subscription->DeliveryThread = KeGetCurrentThread();
                Callback(Subscription,
                         (PCWNF_STATE_NAME)&ExternalName,
                         Events,
                         Stamp,
                         TypeId,
                         Subscription->CallbackContext);
                Subscription->DeliveryThread = NULL;

                if (KeGetCurrentIrql() != PASSIVE_LEVEL)
                {
                    KeBugCheckEx(WORKER_THREAD_RETURNED_AT_BAD_IRQL,
                                 (ULONG_PTR)Callback,
                                 KeGetCurrentIrql(),
                                 (ULONG_PTR)Subscription->CallbackContext,
                                 (ULONG_PTR)Subscription);
                }

                if (KeGetCurrentThread()->ApcStateIndex != OriginalApcEnvironment)
                {
                    KeBugCheckEx(INVALID_PROCESS_ATTACH_ATTEMPT,
                                 (ULONG_PTR)Callback,
                                 (ULONG_PTR)PsGetCurrentProcess(),
                                 KeGetCurrentThread()->ApcStateIndex,
                                 (ULONG_PTR)Subscription);
                }
            }

            if (Instance)
            {
                if (DataSignaled && InterlockedDecrement(&Instance->CurrentDeliveryCount) == 0)
                    ExpWnfNotifyNameSubscribers(Instance, WNF_EVENT_QUIESCENT, FALSE, FALSE);

                ExReleaseRundownProtection(&Instance->RunRef);
            }

            ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
            if (!Subscription->SignaledEventSet || !Subscription->Process)
            {
                if (Subscription->Process)
                    Subscription->SubscriptionState = WNF_SUB_STATE_QUIESCENT;
                break;
            }
        }

        /* The callback may have dropped the subscription, it is freed here then */
        Free = Subscription->FreeAfterDelivery;
        ExReleaseRundownProtection(&Subscription->RunRef);
        if (Free)
        {
            ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
            ExWaitForRundownProtectionRelease(&Subscription->RunRef);
            ExFreePoolWithTag(Subscription, TAG_WNF);
            ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
        }
    }
    ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
}

static
VOID
NTAPI
ExpWnfDispatcherWorker(
    _In_ PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);

    do
    {
        InterlockedAnd(&ExpWnfDispatcherState, ~2);
        KeEnterCriticalRegion();
        ExpWnfDispatchKernelSubscriptions();
        KeLeaveCriticalRegion();
    } while (InterlockedCompareExchange(&ExpWnfDispatcherState, 0, 1) != 1);
}

/* SUBSCRIPTIONS **************************************************************/

/**
 * @brief Changes the events of the subscription a process already has on a name.
 * The process subscription list lock must be held.
 * @return The subscription with run down protection held, or NULL.
 */
static
PWNF_SUBSCRIPTION
ExpWnfUpdateSubscription(
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ PWNF_PROCESS_CONTEXT Context,
    _In_opt_ PEXP_WNF_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_ ULONG EventMask,
    _Out_ PULONG RaisedEvents)
{
    PWNF_SUBSCRIPTION Subscription = NULL;
    PLIST_ENTRY Entry;
    BOOLEAN HadData;
    BOOLEAN DataInFlight;

    *RaisedEvents = 0;

    for (Entry = Context->ProcessSubscriptionListHead.Flink;
         Entry != &Context->ProcessSubscriptionListHead;
         Entry = Entry->Flink)
    {
        Subscription = CONTAINING_RECORD(Entry, WNF_SUBSCRIPTION, ProcessSubscriptionListEntry);
        if (Subscription->NameInstance == Instance)
            break;
        Subscription = NULL;
    }

    if (!Subscription)
        return NULL;

    ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

    HadData = (Subscription->SubscribedEventSet & WNF_EVENT_DATA_CHANGED) != 0;
    if (EventMask & WNF_EVENT_DATA_CHANGED)
    {
        if (!HadData && InterlockedIncrement(&Instance->DataSubscribersCount) == 1)
            *RaisedEvents |= WNF_EVENT_SUBSCRIBERS_PRESENT;
    }
    else if (HadData)
    {
        if (InterlockedDecrement(&Instance->DataSubscribersCount) == 0)
            *RaisedEvents |= WNF_EVENT_NO_SUBSCRIBERS;

        /* A data delivery that was owed is called off */
        if (Subscription->SubscriptionState == WNF_SUB_STATE_IN_DELIVERY)
            DataInFlight = (Subscription->InDeliveryEventSet & WNF_EVENT_DATA_CHANGED) != 0;
        else
            DataInFlight = (Subscription->SignaledEventSet & WNF_EVENT_DATA_CHANGED) != 0;

        if (DataInFlight && InterlockedDecrement(&Instance->CurrentDeliveryCount) == 0)
            *RaisedEvents |= WNF_EVENT_QUIESCENT;
    }

    Subscription->SubscribedEventSet = EventMask;
    Subscription->SignaledEventSet &= EventMask;
    Subscription->InDeliveryEventSet &= EventMask;
    Subscription->CallbackRoutine = Callback;
    Subscription->CallbackContext = CallbackContext;

    if (Subscription->SubscriptionState != WNF_SUB_STATE_QUIESCENT &&
        !Subscription->SignaledEventSet &&
        !Subscription->InDeliveryEventSet)
    {
        RemoveEntryList(&Subscription->PendingSubscriptionListEntry);
        Subscription->SubscriptionState = WNF_SUB_STATE_QUIESCENT;
    }

    ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

    ExAcquireRundownProtection(&Subscription->RunRef);
    return Subscription;
}

/**
 * @brief Adds a subscription of a process to a name.
 * @return The subscription with run down protection held, and the meta events it raised.
 */
static
NTSTATUS
ExpWnfSubscribeNameInstance(
    _In_ PWNF_NAME_INSTANCE Instance,
    _In_ PEPROCESS Process,
    _In_ PWNF_PROCESS_CONTEXT Context,
    _In_opt_ PEXP_WNF_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_ ULONG ChangeStamp,
    _In_ ULONG EventMask,
    _In_ BOOLEAN UserSubscription,
    _Outptr_ PWNF_SUBSCRIPTION *NewSubscription,
    _Out_ PULONG RaisedEvents)
{
    PWNF_SUBSCRIPTION Subscription = NULL;
    PWNF_SUBSCRIPTION Allocated;
    LONGLONG Id;
    ULONG Raised = 0;

    /* A process keeps one subscription per name, a second call just updates it */
    if (UserSubscription)
    {
        ExAcquirePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
        Subscription = ExpWnfUpdateSubscription(Instance, Context, Callback, CallbackContext, EventMask, &Raised);
        ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
    }

    if (!Subscription)
    {
        if (Process != PsInitialSystemProcess)
        {
            Allocated = ExAllocatePoolWithQuotaTag(PagedPool | POOL_QUOTA_FAIL_INSTEAD_OF_RAISE,
                                                   sizeof(*Allocated),
                                                   TAG_WNF);
        }
        else
        {
            Allocated = ExAllocatePoolWithTag(PagedPool, sizeof(*Allocated), TAG_WNF);
        }

        if (!Allocated)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlZeroMemory(Allocated, sizeof(*Allocated));
        Allocated->Header.NodeTypeCode = EXP_WNF_NODE_SUBSCRIPTION;
        Allocated->Header.NodeByteSize = sizeof(*Allocated);
        ExInitializeRundownProtection(&Allocated->RunRef);
        Allocated->CurrentChangeStamp = ChangeStamp;
        Allocated->SubscribedEventSet = EventMask;
        Allocated->CallbackRoutine = Callback;
        Allocated->CallbackContext = CallbackContext;
        Allocated->StateName = Instance->StateName;
        Allocated->ProcessContext = Context;

        /* User subscriptions get a fresh id, kernel ones are known by their address */
        if (UserSubscription)
        {
            do
            {
                Id = InterlockedIncrement64(&ExpWnfSubscriptionIdCounter);
            } while (!Id);
            Allocated->SubscriptionId = (ULONGLONG)Id;
        }
        else
        {
            Allocated->SubscriptionId = (ULONG_PTR)Allocated;
        }

        ExAcquirePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);
        ExAcquirePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);

        if (!Instance->ScopeInstance)
        {
            ExReleasePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
            ExReleasePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);
            ExFreePoolWithTag(Allocated, TAG_WNF);
            return STATUS_OBJECT_NAME_NOT_FOUND;
        }

        if (UserSubscription)
            Subscription = ExpWnfUpdateSubscription(Instance, Context, Callback, CallbackContext, EventMask, &Raised);

        if (!Subscription)
        {
            Subscription = Allocated;
            Allocated = NULL;
            Subscription->Process = Process;
            Subscription->NameInstance = Instance;

            /* One reference for the caller, kernel callers keep a second one as their handle */
            ExAcquireRundownProtection(&Subscription->RunRef);
            if (!UserSubscription)
                ExAcquireRundownProtection(&Subscription->RunRef);

            InsertTailList(&Context->ProcessSubscriptionListHead, &Subscription->ProcessSubscriptionListEntry);
            InsertTailList(&Instance->StateSubscriptionListHead, &Subscription->StateSubscriptionListEntry);

            if ((EventMask & WNF_EVENT_DATA_CHANGED) &&
                InterlockedIncrement(&Instance->DataSubscribersCount) == 1)
            {
                Raised |= WNF_EVENT_SUBSCRIBERS_PRESENT;
            }
        }

        ExReleasePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
        ExReleasePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);

        if (Allocated)
            ExFreePoolWithTag(Allocated, TAG_WNF);
    }

    if (Raised)
        ExpWnfNotifyNameSubscribers(Instance, Raised, TRUE, UserSubscription);

    *RaisedEvents = Raised;
    *NewSubscription = Subscription;
    return STATUS_SUCCESS;
}


/**
 * @brief Removes a subscription. Uses up the run down reference of the caller.
 */
static
VOID
ExpWnfDeleteSubscription(
    _In_ PWNF_SUBSCRIPTION Subscription)
{
    PWNF_PROCESS_CONTEXT Context = Subscription->ProcessContext;
    PWNF_NAME_INSTANCE Instance = NULL;
    PWNF_NAME_INSTANCE Referenced = NULL;
    BOOLEAN LastDataSubscriber = FALSE;
    BOOLEAN LastDelivery = FALSE;
    BOOLEAN Owner = FALSE;
    BOOLEAN Inline = FALSE;
    BOOLEAN InList;

    ExAcquirePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);

    if (Subscription->Process)
    {
        Owner = TRUE;
        Inline = Subscription->Process != PsInitialSystemProcess;

        Instance = Subscription->NameInstance;
        if (Instance)
        {
            ExAcquirePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
            RemoveEntryList(&Subscription->StateSubscriptionListEntry);
            Subscription->NameInstance = NULL;
            if (Subscription->SubscribedEventSet & WNF_EVENT_DATA_CHANGED)
                LastDataSubscriber = InterlockedDecrement(&Instance->DataSubscribersCount) == 0;
        }

        RemoveEntryList(&Subscription->ProcessSubscriptionListEntry);

        ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

        /* Kernel subscriptions in delivery are off the list, the dispatcher holds them */
        InList = (Subscription->SubscriptionState == WNF_SUB_STATE_READY_TO_DELIVER) ||
                 (Subscription->SubscriptionState != WNF_SUB_STATE_QUIESCENT &&
                  Subscription->Process != PsInitialSystemProcess);
        if (InList)
        {
            RemoveEntryList(&Subscription->PendingSubscriptionListEntry);
            Subscription->SubscriptionState = WNF_SUB_STATE_QUIESCENT;
        }

        if (Instance &&
            ((Subscription->SignaledEventSet | Subscription->InDeliveryEventSet) & WNF_EVENT_DATA_CHANGED))
        {
            LastDelivery = InterlockedDecrement(&Instance->CurrentDeliveryCount) == 0;
        }

        Subscription->SignaledEventSet = 0;
        Subscription->InDeliveryEventSet = 0;
        Subscription->Process = NULL;
        ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

        if (Instance)
        {
            if ((LastDataSubscriber || LastDelivery) && ExAcquireRundownProtection(&Instance->RunRef))
                Referenced = Instance;
            ExReleasePushLockExclusive(&Instance->StateSubscriptionListLock.PushLock);
        }
    }

    ExReleasePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);

    if (Referenced)
    {
        if (LastDelivery)
            ExpWnfNotifyNameSubscribers(Referenced, WNF_EVENT_QUIESCENT, TRUE, Inline);
        if (LastDataSubscriber)
            ExpWnfNotifyNameSubscribers(Referenced, WNF_EVENT_NO_SUBSCRIBERS, TRUE, Inline);
        ExReleaseRundownProtection(&Referenced->RunRef);
    }

    ExReleaseRundownProtection(&Subscription->RunRef);
    if (!Owner)
        return;

    /* Dropped from inside its own callback, the dispatcher frees it on return */
    if (Subscription->DeliveryThread == KeGetCurrentThread())
    {
        Subscription->FreeAfterDelivery = TRUE;
        return;
    }

    ExWaitForRundownProtectionRelease(&Subscription->RunRef);
    ExFreePoolWithTag(Subscription, TAG_WNF);
}

/**
 * @brief Subscribes a process to a state name.
 */
static
NTSTATUS
ExpWnfSubscribe(
    _In_ ULONGLONG Name,
    _In_ ULONG ChangeStamp,
    _In_ ULONG EventMask,
    _In_ BOOLEAN UserSubscription,
    _In_opt_ PEXP_WNF_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _Out_opt_ PULONGLONG SubscriptionId,
    _Out_opt_ PWNF_SUBSCRIPTION *KernelSubscription)
{
    PWNF_STATE_NAME_REGISTRATION Registration;
    PWNF_PROCESS_CONTEXT Context;
    PWNF_SCOPE_INSTANCE Scope = NULL;
    PWNF_NAME_INSTANCE Instance = NULL;
    PWNF_SUBSCRIPTION Subscription = NULL;
    ACCESS_MASK Access = 0;
    PEPROCESS Process;
    ULONG Raised;
    ULONG Initial;
    NTSTATUS Status;

    if (EventMask & ~WNF_EVENT_ALL)
        return STATUS_INVALID_PARAMETER;

    if (UserSubscription)
    {
        if (EventMask & (WNF_EVENT_DATA_CHANGED | WNF_EVENT_NAME_DESTROYED))
            Access |= EXP_WNF_ACCESS_QUERY;
        if (EventMask & ~(WNF_EVENT_DATA_CHANGED | WNF_EVENT_NAME_DESTROYED))
            Access |= EXP_WNF_ACCESS_UPDATE;
        Process = PsGetCurrentProcess();
    }
    else
    {
        Process = PsInitialSystemProcess;
    }

    Status = ExpWnfResolveScopeInstance(Process, NULL, ExpWnfNameScope(Name), NULL, &Scope);
    if (!NT_SUCCESS(Status))
        return Status;

    Instance = ExpWnfLookupNameInstance(Scope, Name);
    if (Instance)
    {
        Status = ExpWnfCheckAccess(Instance->StateNameInfo.SecurityDescriptor, Access);
    }
    else if (ExpWnfNameLifetime(Name) == WnfTemporaryStateName)
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else
    {
        Status = ExpWnfReadRegistration(Name, &Registration);
        if (NT_SUCCESS(Status))
        {
            Status = ExpWnfCheckAccess(Registration->SecurityDescriptor, Access);
            if (NT_SUCCESS(Status))
                Status = ExpWnfCreateNameInstance(Scope, Name, Registration, Process, &Instance);
            ExFreePoolWithTag(Registration, TAG_WNF);
        }
    }

    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = ExpWnfGetProcessContext(Process, &Context);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = ExpWnfSubscribeNameInstance(Instance,
                                         Process,
                                         Context,
                                         Callback,
                                         CallbackContext,
                                         ChangeStamp,
                                         EventMask,
                                         UserSubscription,
                                         &Subscription,
                                         &Raised);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Tell the new subscriber where the name stands right now */
    Initial = 0;
    if (ChangeStamp != Instance->CurrentChangeStamp && Instance->StateData)
        Initial |= WNF_EVENT_DATA_CHANGED;
    if (!Instance->CurrentDeliveryCount)
        Initial |= WNF_EVENT_QUIESCENT;
    if (!Raised)
        Initial |= Instance->DataSubscribersCount ? WNF_EVENT_SUBSCRIBERS_PRESENT : WNF_EVENT_NO_SUBSCRIBERS;

    Initial &= EventMask & ~Raised;
    if (Initial)
        ExpWnfNotifySubscription(Instance, Subscription, Initial, UserSubscription);

    if (SubscriptionId)
        *SubscriptionId = Subscription->SubscriptionId;
    if (KernelSubscription)
        *KernelSubscription = Subscription;

Quit:
    if (Subscription)
        ExReleaseRundownProtection(&Subscription->RunRef);
    if (Instance)
        ExReleaseRundownProtection(&Instance->RunRef);
    if (Scope)
        ExReleaseRundownProtection(&Scope->RunRef);

    return Status;
}

/**
 * @brief Drops the subscriptions and temporary names of a process. With Final the context goes too.
 */
static
VOID
ExpWnfDeleteProcessContext(
    _In_ PWNF_PROCESS_CONTEXT Context,
    _In_ BOOLEAN Final)
{
    PWNF_SUBSCRIPTION Subscription;
    PWNF_NAME_INSTANCE Instance;
    PWNF_SCOPE_INSTANCE Scope;

    ExAcquirePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);
    while (!IsListEmpty(&Context->ProcessSubscriptionListHead))
    {
        Subscription = CONTAINING_RECORD(Context->ProcessSubscriptionListHead.Flink,
                                         WNF_SUBSCRIPTION,
                                         ProcessSubscriptionListEntry);
        ExAcquireRundownProtection(&Subscription->RunRef);
        ExReleasePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);

        ExpWnfDeleteSubscription(Subscription);

        ExAcquirePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);
    }
    ExReleasePushLockExclusive(&Context->ProcessSubscriptionListLock.PushLock);

    ExAcquirePushLockExclusive(&Context->TemporaryNamesListLock.PushLock);
    while (!IsListEmpty(&Context->TemporaryNamesListHead))
    {
        Instance = CONTAINING_RECORD(Context->TemporaryNamesListHead.Flink,
                                     WNF_NAME_INSTANCE,
                                     TemporaryNameListEntry);
        Scope = Instance->ScopeInstance;
        if (!Scope || !ExAcquireRundownProtection(&Instance->RunRef))
        {
            /* Already being deleted, take it off here so the loop moves on */
            RemoveEntryList(&Instance->TemporaryNameListEntry);
            InitializeListHead(&Instance->TemporaryNameListEntry);
            Instance->CreatorProcess = NULL;
            continue;
        }
        ExReleasePushLockExclusive(&Context->TemporaryNamesListLock.PushLock);

        ExpWnfNotifyNameSubscribers(Instance, WNF_EVENT_NAME_DESTROYED, FALSE, FALSE);
        ExpWnfDeleteNameInstance(Scope, Instance, TRUE);

        ExAcquirePushLockExclusive(&Context->TemporaryNamesListLock.PushLock);
    }
    ExReleasePushLockExclusive(&Context->TemporaryNamesListLock.PushLock);

    if (!Final)
        return;

    ExAcquirePushLockExclusive(&ExpWnfProcessesListLock);
    RemoveEntryList(&Context->WnfProcessesListEntry);
    ExReleasePushLockExclusive(&ExpWnfProcessesListLock);

    InterlockedCompareExchangePointer(&Context->Process->WnfContext, NULL, Context);

    if (Context->NotificationEvent)
        ObDereferenceObject(Context->NotificationEvent);

    ExFreePoolWithTag(Context, TAG_WNF);
}

/* CALLER HELPERS *************************************************************/

/**
 * @brief Captures the explicit scope argument of a request.
 */
static
NTSTATUS
ExpWnfCaptureScopeId(
    _In_ ULONG Scope,
    _In_ const VOID *ExplicitScope,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PEXP_WNF_SCOPE_ID ScopeId)
{
    PSID CapturedSid;
    PEPROCESS Process;
    ULONG Length;
    NTSTATUS Status;

    ScopeId->Size = 0;
    ScopeId->Reference = NULL;

    switch (Scope)
    {
        case WnfDataScopeSession:
            _SEH2_TRY
            {
                if (PreviousMode != KernelMode)
                    ProbeForRead(ExplicitScope, sizeof(ULONG), sizeof(UCHAR));
                RtlCopyMemory(&ScopeId->Id.SessionId, ExplicitScope, sizeof(ULONG));
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;

            /* The session must exist */
            ScopeId->Reference = MmGetSessionById(ScopeId->Id.SessionId);
            if (!ScopeId->Reference)
                return STATUS_INVALID_PARAMETER;

            ScopeId->Size = sizeof(ULONG);
            return STATUS_SUCCESS;

        case WnfDataScopeUser:
            Status = SepCaptureSid((PSID)ExplicitScope, PreviousMode, PagedPool, FALSE, &CapturedSid);
            if (!NT_SUCCESS(Status))
                return Status;

            Length = RtlLengthSid(CapturedSid);
            if (Length <= sizeof(ScopeId->Id.Sid))
            {
                RtlCopyMemory(ScopeId->Id.Sid, CapturedSid, Length);
                ScopeId->Size = Length;
            }
            else
            {
                Status = STATUS_INVALID_SID;
            }

            SepReleaseSid(CapturedSid, PreviousMode, FALSE);
            return Status;

        case WnfDataScopeProcess:
            /* The scope argument is the process handle itself */
            Status = ObReferenceObjectByHandle((HANDLE)ExplicitScope,
                                               0,
                                               PsProcessType,
                                               PreviousMode,
                                               (PVOID *)&Process,
                                               NULL);
            if (!NT_SUCCESS(Status))
                return Status;

            ScopeId->Reference = Process;
            ScopeId->Id.Process = Process;
            ScopeId->Size = sizeof(PEPROCESS);
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

static
VOID
ExpWnfReleaseScopeId(
    _In_ PEXP_WNF_SCOPE_ID ScopeId)
{
    if (ScopeId->Reference)
        ObDereferenceObject(ScopeId->Reference);
}

/**
 * @brief Checks that a user mode caller may name a scope other than its own.
 */
static
NTSTATUS
ExpWnfCheckCrossScopeAccess(
    _In_ ULONGLONG Name)
{
    PWNF_STATE_NAME_REGISTRATION Registration;
    NTSTATUS Status;

    if (ExpWnfNameScope(Name) == WnfDataScopeProcess)
        return STATUS_SUCCESS;

    /* Well known session names may grant it on their own */
    if (ExpWnfNameScope(Name) == WnfDataScopeSession &&
        ExpWnfNameLifetime(Name) == WnfWellKnownStateName)
    {
        Status = ExpWnfReadRegistration(Name, &Registration);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = ExpWnfCheckAccess(Registration->SecurityDescriptor, EXP_WNF_ACCESS_CROSS_SCOPE);
        ExFreePoolWithTag(Registration, TAG_WNF);
        if (Status != STATUS_ACCESS_DENIED)
            return Status;
    }

    if (!SeSinglePrivilegeCheck(SeTcbPrivilege, UserMode))
        return STATUS_PRIVILEGE_NOT_HELD;

    return STATUS_SUCCESS;
}

/**
 * @brief Finds the instance a query or update works on and checks the caller against it.
 * @return The instance with run down protection held. A query of a registered name may get none.
 */
static
NTSTATUS
ExpWnfAcquireNameForCaller(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ ULONGLONG Name,
    _In_ PEPROCESS Process,
    _In_ ACCESS_MASK Access,
    _In_opt_ const GUID *TypeId,
    _In_ ULONG Size,
    _In_ BOOLEAN AlwaysCreate,
    _Out_ PWNF_NAME_INSTANCE *NameInstance)
{
    PWNF_STATE_NAME_REGISTRATION Registration;
    PWNF_NAME_INSTANCE Instance;
    NTSTATUS Status;

    *NameInstance = NULL;

    Instance = ExpWnfLookupNameInstance(Scope, Name);
    if (Instance)
    {
        Status = ExpWnfCheckAccess(Instance->StateNameInfo.SecurityDescriptor, Access);
        if (NT_SUCCESS(Status))
            Status = ExpWnfCheckTypeId(Instance->StateNameInfo.TypeId, TypeId);
        if (NT_SUCCESS(Status) && Size > Instance->StateNameInfo.MaxStateSize)
            Status = STATUS_INVALID_PARAMETER;

        if (!NT_SUCCESS(Status))
        {
            ExReleaseRundownProtection(&Instance->RunRef);
            return Status;
        }

        *NameInstance = Instance;
        return STATUS_SUCCESS;
    }

    if (ExpWnfNameLifetime(Name) == WnfTemporaryStateName)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    Status = ExpWnfReadRegistration(Name, &Registration);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ExpWnfCheckAccess(Registration->SecurityDescriptor, Access);
    if (NT_SUCCESS(Status))
        Status = ExpWnfCheckTypeId(Registration->TypeId, TypeId);
    if (NT_SUCCESS(Status) && Size > Registration->MaxStateSize)
        Status = STATUS_INVALID_PARAMETER;

    /* A query only brings names to life that have data to show */
    if (NT_SUCCESS(Status) &&
        (AlwaysCreate ||
         ExpWnfNameScope(Name) == WnfDataScopePhysicalMachine ||
         ExpWnfNameHasData(Name)))
    {
        Status = ExpWnfCreateNameInstance(Scope, Name, Registration, Process, NameInstance);
    }

    ExFreePoolWithTag(Registration, TAG_WNF);
    return Status;
}

/**
 * @brief Deletes the instance of a name in one scope.
 */
static
NTSTATUS
ExpWnfDeleteNameFromScope(
    _In_ PWNF_SCOPE_INSTANCE Scope,
    _In_ ULONGLONG Name,
    _In_ PEPROCESS Process,
    _Inout_ PBOOLEAN AccessChecked)
{
    PWNF_NAME_INSTANCE Instance;
    NTSTATUS Status;

    Instance = ExpWnfLookupNameInstance(Scope, Name);
    if (!Instance)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    if (!*AccessChecked)
    {
        Status = ExpWnfCheckAccess(Instance->StateNameInfo.SecurityDescriptor, DELETE);
        if (!NT_SUCCESS(Status))
        {
            ExReleaseRundownProtection(&Instance->RunRef);
            return Status;
        }
        *AccessChecked = TRUE;
    }

    if (ExpWnfNameLifetime(Name) == WnfTemporaryStateName && Instance->CreatorProcess != Process)
    {
        ExReleaseRundownProtection(&Instance->RunRef);
        return STATUS_ACCESS_DENIED;
    }

    ExpWnfNotifyNameSubscribers(Instance, WNF_EVENT_NAME_DESTROYED, TRUE, ExGetPreviousMode() != KernelMode);
    return ExpWnfDeleteNameInstance(Scope, Instance, TRUE) ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief Subscribes a kernel callback to a state name.
 */
NTSTATUS
NTAPI
ExSubscribeWnfStateChange(
    _Out_ PVOID *Subscription,
    _In_ const VOID *StateName,
    _In_ ULONG DeliveryOption,
    _In_ ULONG OriginalChangeStamp,
    _In_ PVOID Callback,
    _In_opt_ PVOID CallbackContext)
{
    PWNF_SUBSCRIPTION NewSubscription = NULL;
    ULONGLONG Name;
    NTSTATUS Status;

    PAGED_CODE();

    KeEnterCriticalRegion();
    Status = ExpWnfCaptureStateName(StateName, KernelMode, &Name);
    if (NT_SUCCESS(Status))
    {
        Status = ExpWnfSubscribe(Name,
                                 OriginalChangeStamp,
                                 DeliveryOption,
                                 FALSE,
                                 (PEXP_WNF_CALLBACK)Callback,
                                 CallbackContext,
                                 NULL,
                                 &NewSubscription);
    }
    KeLeaveCriticalRegion();

    *Subscription = NT_SUCCESS(Status) ? NewSubscription : NULL;
    return Status;
}

/**
 * @brief Reads the data of the name a kernel subscription is on.
 */
NTSTATUS
NTAPI
ExQueryWnfStateData(
    _In_ PVOID Subscription,
    _Out_ PULONG ChangeStamp,
    _Out_writes_bytes_to_opt_(*BufferSize, *BufferSize) PVOID Buffer,
    _Inout_ PULONG BufferSize)
{
    PWNF_SUBSCRIPTION KernelSubscription = Subscription;
    PWNF_PROCESS_CONTEXT Context = KernelSubscription->ProcessContext;
    PWNF_NAME_INSTANCE Instance;
    NTSTATUS Status;

    PAGED_CODE();

    KeEnterCriticalRegion();

    ExAcquirePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
    Instance = KernelSubscription->NameInstance;
    if (Instance && !ExAcquireRundownProtection(&Instance->RunRef))
        Instance = NULL;
    ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);

    if (Instance)
    {
        Status = ExpWnfReadStateData(Instance, ChangeStamp, Buffer, *BufferSize, BufferSize);
        ExReleaseRundownProtection(&Instance->RunRef);
    }
    else
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }

    KeLeaveCriticalRegion();
    return Status;
}

/**
 * @brief Drops a kernel subscription. Calls already running finish first.
 */
VOID
NTAPI
ExUnsubscribeWnfStateChange(
    _In_opt_ PVOID Subscription)
{
    PAGED_CODE();

    if (!Subscription)
        return;

    KeEnterCriticalRegion();
    ExpWnfDeleteSubscription(Subscription);
    KeLeaveCriticalRegion();
}

/**
 * @brief Makes a new state name.
 */
NTSTATUS
NTAPI
NtCreateWnfStateName(
    _Out_ PWNF_STATE_NAME StateName,
    _In_ WNF_STATE_NAME_LIFETIME NameLifetime,
    _In_ WNF_DATA_SCOPE DataScope,
    _In_ BOOLEAN PersistData,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_ ULONG MaximumStateSize,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    WNF_STATE_NAME_REGISTRATION Registration;
    PSECURITY_DESCRIPTOR Captured = NULL;
    PWNF_SCOPE_INSTANCE Scope = NULL;
    PWNF_NAME_INSTANCE Instance;
    WNF_TYPE_ID CapturedType;
    PCWNF_TYPE_ID Type = TypeId;
    ULONGLONG External;
    ULONGLONG Name;
    PEPROCESS Process;
    NTSTATUS Status;

    PAGED_CODE();

    KeEnterCriticalRegion();

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(StateName, sizeof(*StateName), sizeof(UCHAR));
            if (TypeId)
            {
                ProbeForRead(TypeId, sizeof(*TypeId), sizeof(UCHAR));
                RtlCopyMemory(&CapturedType, TypeId, sizeof(CapturedType));
                Type = &CapturedType;
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;
    }

    /* A name always has a descriptor, there is no default one */
    if (!SecurityDescriptor)
    {
        Status = STATUS_ACCESS_VIOLATION;
        goto Quit;
    }

    Status = SeCaptureSecurityDescriptor(SecurityDescriptor, PreviousMode, PagedPool, TRUE, &Captured);
    if (!NT_SUCCESS(Status))
        goto Quit;

    ExpWnfSpecializeSecurityDescriptor(Captured);

    if ((ULONG)NameLifetime < WnfPermanentStateName ||
        (ULONG)NameLifetime > WnfTemporaryStateName ||
        (ULONG)DataScope > WnfDataScopeMachine ||
        (PersistData && ((DataScope != WnfDataScopeSystem && DataScope != WnfDataScopeMachine) ||
                         NameLifetime != WnfPermanentStateName)) ||
        MaximumStateSize > WNF_MAXIMUM_DATA_SIZE ||
        (DataScope == WnfDataScopeProcess && NameLifetime == WnfTemporaryStateName))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (NameLifetime != WnfTemporaryStateName &&
        !SeSinglePrivilegeCheck(SeCreatePermanentPrivilege, PreviousMode))
    {
        Status = STATUS_PRIVILEGE_NOT_HELD;
        goto Quit;
    }

    Status = ExpWnfGenerateStateName(NameLifetime, DataScope, PersistData, &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    External = Name ^ WNF_STATE_KEY;
    _SEH2_TRY
    {
        RtlCopyMemory(StateName, &External, sizeof(External));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Quit);
    }
    _SEH2_END;

    Registration.MaxStateSize = MaximumStateSize;
    Registration.TypeId = (PWNF_TYPE_ID)Type;
    Registration.SecurityDescriptor = Captured;

    if (NameLifetime == WnfTemporaryStateName)
    {
        /* Temporary names live in the scope of their creator */
        Process = (PreviousMode != KernelMode) ? PsGetCurrentProcess() : PsInitialSystemProcess;
        Status = ExpWnfResolveScopeInstance(Process, NULL, DataScope, NULL, &Scope);
        if (NT_SUCCESS(Status))
        {
            Status = ExpWnfCreateNameInstance(Scope, Name, &Registration, Process, &Instance);
            if (NT_SUCCESS(Status))
                ExReleaseRundownProtection(&Instance->RunRef);
        }
    }
    else
    {
        Status = ExpWnfRegisterPermanentName(Name, &Registration);
    }

Quit:
    if (Scope)
        ExReleaseRundownProtection(&Scope->RunRef);
    if (Captured)
        SeReleaseSecurityDescriptor(Captured, PreviousMode, TRUE);

    KeLeaveCriticalRegion();
    return Status;
}

/**
 * @brief Deletes a state name, along with every instance of it.
 */
NTSTATUS
NTAPI
NtDeleteWnfStateName(
    _In_ PCWNF_STATE_NAME StateName)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PWNF_STATE_NAME_REGISTRATION Registration;
    PWNF_SCOPE_MAP_ENTRY MapEntry;
    PWNF_SCOPE_INSTANCE Scope;
    PLIST_ENTRY Entry;
    PEPROCESS Process;
    BOOLEAN AccessChecked;
    BOOLEAN Unregistered = FALSE;
    ULONGLONG Name;
    ULONG Lifetime;
    ULONG DataScope;
    NTSTATUS Status;

    PAGED_CODE();

    KeEnterCriticalRegion();

    Status = ExpWnfCaptureStateName(StateName, PreviousMode, &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Lifetime = ExpWnfNameLifetime(Name);
    DataScope = ExpWnfNameScope(Name);
    if (Lifetime == WnfWellKnownStateName)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    AccessChecked = (PreviousMode == KernelMode);
    if (Lifetime != WnfTemporaryStateName)
    {
        if (!AccessChecked)
        {
            Status = ExpWnfReadRegistration(Name, &Registration);
            if (!NT_SUCCESS(Status))
                goto Quit;

            Status = ExpWnfCheckAccess(Registration->SecurityDescriptor, DELETE);
            ExFreePoolWithTag(Registration, TAG_WNF);
            if (!NT_SUCCESS(Status))
                goto Quit;
            AccessChecked = TRUE;
        }

        /* Once the registration is gone the name is gone */
        Unregistered = NT_SUCCESS(ExpWnfDeletePermanentName(Name));
    }

    Process = (PreviousMode != KernelMode) ? PsGetCurrentProcess() : PsInitialSystemProcess;

    if (Lifetime == WnfTemporaryStateName)
    {
        Status = ExpWnfResolveScopeInstance(Process, NULL, DataScope, NULL, &Scope);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Status = ExpWnfDeleteNameFromScope(Scope, Name, Process, &AccessChecked);
        ExReleaseRundownProtection(&Scope->RunRef);
    }
    else if (ExpWnfHostState.ScopeMap)
    {
        /* Other lifetimes may have an instance in every scope of their kind */
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        MapEntry = &ExpWnfHostState.ScopeMap->ByDataScope[DataScope];
        ExAcquirePushLockShared(&MapEntry->Lock);
        for (Entry = MapEntry->ListHead.Flink; Entry != &MapEntry->ListHead; Entry = Entry->Flink)
        {
            Scope = CONTAINING_RECORD(Entry, WNF_SCOPE_INSTANCE, ResolverListEntry);
            if (!ExAcquireRundownProtection(&Scope->RunRef))
                continue;

            Status = ExpWnfDeleteNameFromScope(Scope, Name, Process, &AccessChecked);
            ExReleaseRundownProtection(&Scope->RunRef);
            if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
                break;
        }
        ExReleasePushLockShared(&MapEntry->Lock);
    }

    if (ExpWnfNameHasData(Name))
        ExpWnfDeletePermanentStateData(NULL, Name);

Quit:
    KeLeaveCriticalRegion();
    return Unregistered ? STATUS_SUCCESS : Status;
}

/**
 * @brief Throws away the data of a state name without telling subscribers.
 */
NTSTATUS
NTAPI
NtDeleteWnfStateData(
    _In_ PCWNF_STATE_NAME StateName,
    _In_opt_ const VOID *ExplicitScope)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PWNF_STATE_NAME_REGISTRATION Registration;
    PWNF_SCOPE_INSTANCE Scope = NULL;
    PWNF_NAME_INSTANCE Instance = NULL;
    EXP_WNF_SCOPE_ID ScopeId;
    ACCESS_MASK Access;
    ULONGLONG Name;
    PEPROCESS Process;
    PETHREAD Thread;
    NTSTATUS Status;

    PAGED_CODE();

    ScopeId.Reference = NULL;
    KeEnterCriticalRegion();

    Status = ExpWnfCaptureStateName(StateName, PreviousMode, &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (ExplicitScope)
    {
        Status = ExpWnfCaptureScopeId(ExpWnfNameScope(Name), ExplicitScope, PreviousMode, &ScopeId);
        if (!NT_SUCCESS(Status))
            goto Quit;

        if (PreviousMode != KernelMode)
        {
            Status = ExpWnfCheckCrossScopeAccess(Name);
            if (!NT_SUCCESS(Status))
                goto Quit;
        }
    }

    if (PreviousMode != KernelMode)
    {
        Access = EXP_WNF_ACCESS_UPDATE;
        Process = PsGetCurrentProcess();
        Thread = PsGetCurrentThread();
    }
    else
    {
        Access = 0;
        Process = PsInitialSystemProcess;
        Thread = NULL;
    }

    Status = ExpWnfResolveScopeInstance(Process,
                                        Thread,
                                        ExpWnfNameScope(Name),
                                        ExplicitScope ? &ScopeId : NULL,
                                        &Scope);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Instance = ExpWnfLookupNameInstance(Scope, Name);
    if (!Instance)
    {
        if (ExpWnfNameLifetime(Name) == WnfTemporaryStateName)
        {
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto Quit;
        }

        Status = ExpWnfReadRegistration(Name, &Registration);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Status = ExpWnfCheckAccess(Registration->SecurityDescriptor, Access);
        ExFreePoolWithTag(Registration, TAG_WNF);
        if (!NT_SUCCESS(Status))
            goto Quit;

        /* No instance, but stored data may still be around */
        if (ExpWnfNameHasData(Name))
        {
            Status = ExpWnfDeletePermanentStateData(Scope, Name);
            if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
                Status = STATUS_SUCCESS;
        }
        goto Quit;
    }

    Status = ExpWnfCheckAccess(Instance->StateNameInfo.SecurityDescriptor, Access);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Only the creator may clear a temporary name */
    if (ExpWnfNameLifetime(Name) == WnfTemporaryStateName && Instance->CreatorProcess != Process)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    if (ExpWnfNameHasData(Name))
    {
        Status = ExpWnfDeletePermanentStateData(Scope, Name);
        if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
            goto Quit;
    }

    ExpWnfDeleteStateData(Instance);
    Status = STATUS_SUCCESS;

Quit:
    if (Instance)
        ExReleaseRundownProtection(&Instance->RunRef);
    if (Scope)
        ExReleaseRundownProtection(&Scope->RunRef);

    KeLeaveCriticalRegion();
    ExpWnfReleaseScopeId(&ScopeId);
    return Status;
}

/**
 * @brief Answers questions about a state name: does it exist, has it subscribers, is it quiescent.
 */
NTSTATUS
NTAPI
NtQueryWnfStateNameInformation(
    _In_ PCWNF_STATE_NAME StateName,
    _In_ WNF_STATE_NAME_INFORMATION NameInfoClass,
    _In_opt_ const VOID *ExplicitScope,
    _Out_writes_bytes_(InfoBufferSize) PVOID InfoBuffer,
    _In_ ULONG InfoBufferSize)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PWNF_STATE_NAME_REGISTRATION Registration = NULL;
    PWNF_SCOPE_INSTANCE Scope = NULL;
    PWNF_NAME_INSTANCE Instance = NULL;
    EXP_WNF_SCOPE_ID ScopeId;
    ACCESS_MASK Access = 0;
    PEPROCESS Process;
    PETHREAD Thread = NULL;
    ULONGLONG Name;
    ULONG Answer = 0;
    NTSTATUS Status;

    PAGED_CODE();

    ScopeId.Reference = NULL;
    KeEnterCriticalRegion();

    Status = ExpWnfCaptureStateName(StateName, PreviousMode, &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (NameInfoClass != WnfInfoStateNameExist &&
        NameInfoClass != WnfInfoSubscribersPresent &&
        NameInfoClass != WnfInfoIsQuiescent)
    {
        Status = STATUS_INVALID_INFO_CLASS;
        goto Quit;
    }

    if (InfoBufferSize < sizeof(ULONG))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(InfoBuffer, InfoBufferSize, sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;
    }

    if (ExplicitScope)
    {
        /* Existence is asked about the caller's own scope only */
        if (NameInfoClass == WnfInfoStateNameExist)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }

        Status = ExpWnfCaptureScopeId(ExpWnfNameScope(Name), ExplicitScope, PreviousMode, &ScopeId);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    if (PreviousMode != KernelMode)
    {
        Process = PsGetCurrentProcess();
        if (NameInfoClass != WnfInfoStateNameExist)
        {
            if (ExplicitScope)
            {
                Status = ExpWnfCheckCrossScopeAccess(Name);
                if (!NT_SUCCESS(Status))
                    goto Quit;
            }

            Access = EXP_WNF_ACCESS_UPDATE;
            Thread = PsGetCurrentThread();
        }
    }
    else
    {
        Process = PsInitialSystemProcess;
    }

    Status = ExpWnfResolveScopeInstance(Process,
                                        Thread,
                                        ExpWnfNameScope(Name),
                                        ExplicitScope ? &ScopeId : NULL,
                                        &Scope);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Instance = ExpWnfLookupNameInstance(Scope, Name);
    if (Instance)
    {
        Status = ExpWnfCheckAccess(Instance->StateNameInfo.SecurityDescriptor, Access);
    }
    else if (ExpWnfNameLifetime(Name) == WnfTemporaryStateName)
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else
    {
        Status = ExpWnfReadRegistration(Name, &Registration);
        if (NT_SUCCESS(Status))
            Status = ExpWnfCheckAccess(Registration->SecurityDescriptor, Access);
    }

    if (!NT_SUCCESS(Status))
        goto Quit;

    switch (NameInfoClass)
    {
        case WnfInfoSubscribersPresent:
            Answer = (Instance && Instance->DataSubscribersCount) ? 1 : 0;
            break;

        case WnfInfoIsQuiescent:
            Answer = (!Instance || !Instance->CurrentDeliveryCount) ? 1 : 0;
            break;

        default:
            Answer = 1;
            break;
    }

Quit:
    /* A name that cannot be found simply does not exist */
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND && NameInfoClass == WnfInfoStateNameExist)
    {
        Answer = 0;
        Status = STATUS_SUCCESS;
    }

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            *(PULONG)InfoBuffer = Answer;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    if (Instance)
        ExReleaseRundownProtection(&Instance->RunRef);
    if (Scope)
        ExReleaseRundownProtection(&Scope->RunRef);
    if (Registration)
        ExFreePoolWithTag(Registration, TAG_WNF);

    KeLeaveCriticalRegion();
    ExpWnfReleaseScopeId(&ScopeId);
    return Status;
}

/**
 * @brief Reads the data of a state name.
 */
NTSTATUS
NTAPI
NtQueryWnfStateData(
    _In_ PCWNF_STATE_NAME StateName,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_opt_ const VOID *ExplicitScope,
    _Out_ PWNF_CHANGE_STAMP ChangeStamp,
    _Out_writes_bytes_to_opt_(*BufferSize, *BufferSize) PVOID Buffer,
    _Inout_ PULONG BufferSize)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PWNF_SCOPE_INSTANCE Scope = NULL;
    PWNF_NAME_INSTANCE Instance = NULL;
    EXP_WNF_SCOPE_ID ScopeId;
    WNF_TYPE_ID CapturedType;
    const GUID *Type = NULL;
    PEPROCESS Process;
    PETHREAD Thread;
    ULONGLONG Name;
    ULONG Size = 0;
    NTSTATUS Status;

    PAGED_CODE();

    ScopeId.Reference = NULL;
    KeEnterCriticalRegion();

    Status = ExpWnfCaptureStateName(StateName, PreviousMode, &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            if (TypeId)
            {
                ProbeForRead(TypeId, sizeof(*TypeId), sizeof(UCHAR));
                RtlCopyMemory(&CapturedType, TypeId, sizeof(CapturedType));
                Type = &CapturedType.TypeId;
            }
            ProbeForWriteUlong(ChangeStamp);
            ProbeForWriteUlong(BufferSize);
            Size = *BufferSize;
            if (Size)
                ProbeForWrite(Buffer, Size, sizeof(UCHAR));
        }
        else
        {
            if (TypeId)
                Type = &TypeId->TypeId;
            Size = *BufferSize;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Quit);
    }
    _SEH2_END;

    if (ExplicitScope)
    {
        Status = ExpWnfCaptureScopeId(ExpWnfNameScope(Name), ExplicitScope, PreviousMode, &ScopeId);
        if (!NT_SUCCESS(Status))
            goto Quit;

        if (PreviousMode != KernelMode)
        {
            Status = ExpWnfCheckCrossScopeAccess(Name);
            if (!NT_SUCCESS(Status))
                goto Quit;
        }
    }

    Process = (PreviousMode != KernelMode) ? PsGetCurrentProcess() : PsInitialSystemProcess;
    Thread = (PreviousMode != KernelMode) ? PsGetCurrentThread() : NULL;

    Status = ExpWnfResolveScopeInstance(Process,
                                        Thread,
                                        ExpWnfNameScope(Name),
                                        ExplicitScope ? &ScopeId : NULL,
                                        &Scope);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = ExpWnfAcquireNameForCaller(Scope,
                                        Name,
                                        Process,
                                        (PreviousMode != KernelMode) ? EXP_WNF_ACCESS_QUERY : 0,
                                        Type,
                                        0,
                                        FALSE,
                                        &Instance);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* The caller buffers were probed above and are written in place */
    if (Instance)
    {
        Status = ExpWnfReadStateData(Instance, ChangeStamp, Buffer, Size, BufferSize);
    }
    else
    {
        _SEH2_TRY
        {
            *ChangeStamp = 0;
            *BufferSize = 0;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

Quit:
    if (Instance)
        ExReleaseRundownProtection(&Instance->RunRef);
    if (Scope)
        ExReleaseRundownProtection(&Scope->RunRef);

    KeLeaveCriticalRegion();
    ExpWnfReleaseScopeId(&ScopeId);
    return Status;
}

/**
 * @brief Publishes new data on a state name and tells its subscribers.
 */
NTSTATUS
NTAPI
NtUpdateWnfStateData(
    _In_ PCWNF_STATE_NAME StateName,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_opt_ ULONG Length,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_opt_ const VOID *ExplicitScope,
    _In_ WNF_CHANGE_STAMP MatchingChangeStamp,
    _In_ LOGICAL CheckStamp)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PWNF_SCOPE_INSTANCE Scope = NULL;
    PWNF_NAME_INSTANCE Instance = NULL;
    EXP_WNF_SCOPE_ID ScopeId;
    WNF_TYPE_ID CapturedType;
    const GUID *Type = NULL;
    PEPROCESS Process;
    PETHREAD Thread;
    ULONGLONG Name;
    NTSTATUS Status;

    PAGED_CODE();

    ScopeId.Reference = NULL;
    KeEnterCriticalRegion();

    Status = ExpWnfCaptureStateName(StateName, PreviousMode, &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* The data is read straight from the caller when it is published */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Buffer, Length, sizeof(UCHAR));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;
    }

    if (TypeId)
    {
        if (PreviousMode != KernelMode)
        {
            _SEH2_TRY
            {
                ProbeForRead(TypeId, sizeof(*TypeId), sizeof(UCHAR));
                RtlCopyMemory(&CapturedType, TypeId, sizeof(CapturedType));
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                _SEH2_YIELD(goto Quit);
            }
            _SEH2_END;
            Type = &CapturedType.TypeId;
        }
        else
        {
            Type = &TypeId->TypeId;
        }
    }

    if (ExplicitScope)
    {
        Status = ExpWnfCaptureScopeId(ExpWnfNameScope(Name), ExplicitScope, PreviousMode, &ScopeId);
        if (!NT_SUCCESS(Status))
            goto Quit;

        if (PreviousMode != KernelMode)
        {
            Status = ExpWnfCheckCrossScopeAccess(Name);
            if (!NT_SUCCESS(Status))
                goto Quit;
        }
    }

    if (PreviousMode != KernelMode)
    {
        Process = PsGetCurrentProcess();
        Thread = PsGetCurrentThread();

        /* A process does not publish into its own process scope */
        if (ExpWnfNameScope(Name) == WnfDataScopeProcess &&
            (!ExplicitScope || ScopeId.Id.Process == Process))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }
    }
    else
    {
        Process = PsInitialSystemProcess;
        Thread = NULL;
    }

    Status = ExpWnfResolveScopeInstance(Process,
                                        Thread,
                                        ExpWnfNameScope(Name),
                                        ExplicitScope ? &ScopeId : NULL,
                                        &Scope);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = ExpWnfAcquireNameForCaller(Scope,
                                        Name,
                                        Process,
                                        (PreviousMode != KernelMode) ? EXP_WNF_ACCESS_UPDATE : 0,
                                        Type,
                                        Length,
                                        TRUE,
                                        &Instance);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = ExpWnfWriteStateData(Instance, Buffer, Length, MatchingChangeStamp, CheckStamp != FALSE);
    if (NT_SUCCESS(Status))
        ExpWnfNotifyNameSubscribers(Instance, WNF_EVENT_DATA_CHANGED, TRUE, PreviousMode != KernelMode);

Quit:
    if (Instance)
        ExReleaseRundownProtection(&Instance->RunRef);
    if (Scope)
        ExReleaseRundownProtection(&Scope->RunRef);

    KeLeaveCriticalRegion();
    ExpWnfReleaseScopeId(&ScopeId);
    return Status;
}

/**
 * @brief Subscribes the calling process to a state name.
 */
NTSTATUS
NTAPI
NtSubscribeWnfStateChange(
    _In_ PCWNF_STATE_NAME StateName,
    _In_opt_ WNF_CHANGE_STAMP ChangeStamp,
    _In_ ULONG EventMask,
    _Out_opt_ PULONG64 SubscriptionId)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ULONGLONG Id = 0;
    ULONGLONG Name;
    NTSTATUS Status;

    PAGED_CODE();

    if (SubscriptionId)
    {
        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
                ProbeForWrite(SubscriptionId, sizeof(*SubscriptionId), sizeof(UCHAR));
            *SubscriptionId = 0;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    KeEnterCriticalRegion();
    Status = ExpWnfCaptureStateName(StateName, PreviousMode, &Name);
    if (NT_SUCCESS(Status))
        Status = ExpWnfSubscribe(Name, ChangeStamp, EventMask, TRUE, NULL, NULL, &Id, NULL);
    KeLeaveCriticalRegion();

    if (NT_SUCCESS(Status) && SubscriptionId)
    {
        _SEH2_TRY
        {
            *SubscriptionId = Id;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

/**
 * @brief Drops the subscription of the calling process on a state name.
 */
NTSTATUS
NTAPI
NtUnsubscribeWnfStateChange(
    _In_ PCWNF_STATE_NAME StateName)
{
    PWNF_SUBSCRIPTION Subscription = NULL;
    PWNF_PROCESS_CONTEXT Context;
    PLIST_ENTRY Entry;
    ULONGLONG Name;
    NTSTATUS Status;

    PAGED_CODE();

    KeEnterCriticalRegion();

    Status = ExpWnfCaptureStateName(StateName, ExGetPreviousMode(), &Name);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Context = ExpWnfFindProcessContext(PsGetCurrentProcess());
    if (!Context)
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Quit;
    }

    ExAcquirePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
    for (Entry = Context->ProcessSubscriptionListHead.Flink;
         Entry != &Context->ProcessSubscriptionListHead;
         Entry = Entry->Flink)
    {
        Subscription = CONTAINING_RECORD(Entry, WNF_SUBSCRIPTION, ProcessSubscriptionListEntry);
        if (Subscription->StateName == Name)
        {
            ExAcquireRundownProtection(&Subscription->RunRef);
            break;
        }
        Subscription = NULL;
    }
    ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);

    if (!Subscription)
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Quit;
    }

    ExpWnfDeleteSubscription(Subscription);
    Status = STATUS_SUCCESS;

Quit:
    KeLeaveCriticalRegion();
    return Status;
}

/**
 * @brief Sets the event the calling process waits on for notifications. Only once per process.
 */
NTSTATUS
NTAPI
NtSetWnfProcessNotificationEvent(
    _In_ HANDLE NotificationEvent)
{
    PWNF_PROCESS_CONTEXT Context;
    PKEVENT Event;
    NTSTATUS Status;

    PAGED_CODE();

    KeEnterCriticalRegion();

    Status = ExpWnfGetProcessContext(PsGetCurrentProcess(), &Context);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(NotificationEvent,
                                           EVENT_MODIFY_STATE,
                                           ExEventObjectType,
                                           UserMode,
                                           (PVOID *)&Event,
                                           NULL);
        if (NT_SUCCESS(Status) &&
            InterlockedCompareExchangePointer((PVOID *)&Context->NotificationEvent, Event, NULL))
        {
            ObDereferenceObject(Event);
            Status = STATUS_ALREADY_REGISTERED;
        }
    }

    KeLeaveCriticalRegion();
    return Status;
}

/**
 * @brief Finishes a delivery the process was handed earlier.
 */
static
VOID
ExpWnfCompleteSubscription(
    _In_ PWNF_PROCESS_CONTEXT Context,
    _In_ ULONGLONG Name,
    _In_ ULONGLONG SubscriptionId,
    _In_ NTSTATUS DeliveryStatus)
{
    PWNF_SUBSCRIPTION Subscription;
    PWNF_NAME_INSTANCE Quiescent = NULL;
    PWNF_NAME_INSTANCE Instance;
    PLIST_ENTRY Entry;

    ExAcquirePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
    ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

    for (Entry = Context->DeliveryPendingListHead.Flink;
         Entry != &Context->DeliveryPendingListHead;
         Entry = Entry->Flink)
    {
        Subscription = CONTAINING_RECORD(Entry, WNF_SUBSCRIPTION, PendingSubscriptionListEntry);
        if (Subscription->SubscriptionId != SubscriptionId ||
            Subscription->StateName != Name ||
            (Subscription->SubscriptionState != WNF_SUB_STATE_IN_DELIVERY &&
             Subscription->SubscriptionState != WNF_SUB_STATE_RETRY))
        {
            continue;
        }

        if (Subscription->SignaledEventSet)
        {
            /* More came in meanwhile, a failed data delivery is owed again */
            Subscription->SubscriptionState = WNF_SUB_STATE_READY_TO_DELIVER;
            if (DeliveryStatus == STATUS_RETRY)
                Subscription->SignaledEventSet |= WNF_EVENT_DATA_CHANGED & Subscription->SubscribedEventSet;
        }
        else if (DeliveryStatus != STATUS_SUCCESS)
        {
            Subscription->SubscriptionState = WNF_SUB_STATE_RETRY;
        }
        else
        {
            Subscription->SubscriptionState = WNF_SUB_STATE_QUIESCENT;
            RemoveEntryList(&Subscription->PendingSubscriptionListEntry);
        }

        if (Subscription->SubscriptionState != WNF_SUB_STATE_RETRY)
        {
            Instance = Subscription->NameInstance;
            if (Instance &&
                !(Subscription->SignaledEventSet & WNF_EVENT_DATA_CHANGED) &&
                (Subscription->InDeliveryEventSet & WNF_EVENT_DATA_CHANGED) &&
                InterlockedDecrement(&Instance->CurrentDeliveryCount) == 0 &&
                ExAcquireRundownProtection(&Instance->RunRef))
            {
                Quiescent = Instance;
            }
            Subscription->InDeliveryEventSet = 0;
        }
        break;
    }

    ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
    ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);

    if (Quiescent)
    {
        ExpWnfNotifyNameSubscribers(Quiescent, WNF_EVENT_QUIESCENT, TRUE, TRUE);
        ExReleaseRundownProtection(&Quiescent->RunRef);
    }
}

/**
 * @brief Hands the next pending delivery of the process out in a descriptor.
 */
static
NTSTATUS
ExpWnfDeliverNotification(
    _In_ PWNF_PROCESS_CONTEXT Context,
    _Out_writes_bytes_(DescriptorSize) PWNF_DELIVERY_DESCRIPTOR Descriptor,
    _In_ ULONG DescriptorSize)
{
    PWNF_DELIVERY_DESCRIPTOR Staging;
    PWNF_SUBSCRIPTION Subscription;
    PWNF_NAME_INSTANCE Instance;
    PLIST_ENTRY Entry;
    ULONG StagingSize;
    ULONG Events;
    ULONG Signaled;
    ULONG Stamp;
    ULONG DataSize;
    NTSTATUS FirstError = STATUS_NO_MORE_ENTRIES;
    NTSTATUS Status;

    /* Built in pool and copied out once no lock is held */
    StagingSize = min(DescriptorSize, (ULONG)sizeof(*Staging) + WNF_MAXIMUM_DATA_SIZE);
    Staging = ExAllocatePoolWithTag(PagedPool, StagingSize, TAG_WNF);
    if (!Staging)
        return STATUS_INSUFFICIENT_RESOURCES;

Restart:
    ExAcquirePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
    ExAcquirePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);

    Entry = Context->DeliveryPendingListHead.Flink;
    while (Entry != &Context->DeliveryPendingListHead)
    {
        Subscription = CONTAINING_RECORD(Entry, WNF_SUBSCRIPTION, PendingSubscriptionListEntry);
        Entry = Entry->Flink;

        if (Subscription->SubscriptionState != WNF_SUB_STATE_READY_TO_DELIVER)
            continue;

        Instance = Subscription->NameInstance;
        if (Instance && !ExAcquireRundownProtection(&Instance->RunRef))
            Instance = NULL;

        Events = Subscription->SignaledEventSet & Subscription->SubscribedEventSet;
        if (!Instance)
            Events &= ~WNF_EVENT_DATA_CHANGED;

        RtlZeroMemory(Staging, sizeof(*Staging));
        Staging->SubscriptionId = Subscription->SubscriptionId;
        *(PULONGLONG)&Staging->StateName = Subscription->StateName ^ WNF_STATE_KEY;
        Staging->EventMask = Events;
        Staging->StateDataOffset = sizeof(*Staging);

        if (Events & WNF_EVENT_DATA_CHANGED)
        {
            if (Instance->StateNameInfo.TypeId)
                Staging->TypeId = *Instance->StateNameInfo.TypeId;

            Status = ExpWnfReadStateData(Instance,
                                         &Stamp,
                                         Staging + 1,
                                         StagingSize - sizeof(*Staging),
                                         &DataSize);
            if (!NT_SUCCESS(Status))
            {
                if (FirstError == STATUS_NO_MORE_ENTRIES)
                    FirstError = Status;
                ExReleaseRundownProtection(&Instance->RunRef);
                continue;
            }

            Staging->ChangeStamp = Stamp;
            Staging->StateDataSize = DataSize;

            /* Data that was deleted meanwhile is not delivered */
            if (!Stamp)
                Events &= ~WNF_EVENT_DATA_CHANGED;
        }

        if (Events)
        {
            Subscription->InDeliveryEventSet = Events;
            Subscription->SignaledEventSet = 0;
            Subscription->SubscriptionState = WNF_SUB_STATE_IN_DELIVERY;

            ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
            ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
            if (Instance)
                ExReleaseRundownProtection(&Instance->RunRef);

            _SEH2_TRY
            {
                RtlCopyMemory(Descriptor, Staging, sizeof(*Staging) + Staging->StateDataSize);
                Status = STATUS_SUCCESS;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            ExFreePoolWithTag(Staging, TAG_WNF);
            return Status;
        }

        /* Nothing left to hand out, the subscription goes quiet */
        RemoveEntryList(&Subscription->PendingSubscriptionListEntry);
        Subscription->SubscriptionState = WNF_SUB_STATE_QUIESCENT;
        Signaled = Subscription->SignaledEventSet;
        Subscription->SignaledEventSet = 0;
        Subscription->InDeliveryEventSet = 0;

        if (Instance)
        {
            if ((Signaled & WNF_EVENT_DATA_CHANGED) &&
                InterlockedDecrement(&Instance->CurrentDeliveryCount) == 0)
            {
                ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
                ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);
                ExpWnfNotifyNameSubscribers(Instance, WNF_EVENT_QUIESCENT, TRUE, TRUE);
                ExReleaseRundownProtection(&Instance->RunRef);
                goto Restart;
            }

            ExReleaseRundownProtection(&Instance->RunRef);
        }
    }

    ExReleasePushLockExclusive(&Context->DeliveryPendingListLock.PushLock);
    ExReleasePushLockShared(&Context->ProcessSubscriptionListLock.PushLock);

    ExFreePoolWithTag(Staging, TAG_WNF);
    return FirstError;
}

/**
 * @brief Completes the last delivery of the process and fetches the next one.
 */
NTSTATUS
NTAPI
NtGetCompleteWnfStateSubscription(
    _In_opt_ PWNF_STATE_NAME OldDescriptorStateName,
    _In_opt_ ULONG64 *OldSubscriptionId,
    _In_opt_ ULONG OldDescriptorEventMask,
    _In_opt_ ULONG OldDescriptorStatus,
    _Out_writes_bytes_(DescriptorSize) PWNF_DELIVERY_DESCRIPTOR NewDeliveryDescriptor,
    _In_ ULONG DescriptorSize)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PWNF_PROCESS_CONTEXT Context;
    ULONGLONG SubscriptionId;
    ULONGLONG Name;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;

    PAGED_CODE();

    KeEnterCriticalRegion();

    Context = ExpWnfFindProcessContext(PsGetCurrentProcess());
    if (!Context)
        goto Quit;

    if (OldDescriptorStateName && OldSubscriptionId)
    {
        if (!OldDescriptorEventMask ||
            (OldDescriptorStatus != STATUS_SUCCESS && OldDescriptorStatus != (ULONG)STATUS_RETRY))
        {
            goto Quit;
        }

        _SEH2_TRY
        {
            if (PreviousMode != KernelMode)
            {
                ProbeForRead(OldDescriptorStateName, sizeof(ULONGLONG), sizeof(UCHAR));
                ProbeForRead(OldSubscriptionId, sizeof(ULONGLONG), sizeof(UCHAR));
            }
            RtlCopyMemory(&Name, OldDescriptorStateName, sizeof(Name));
            RtlCopyMemory(&SubscriptionId, OldSubscriptionId, sizeof(SubscriptionId));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;

        ExpWnfCompleteSubscription(Context, Name ^ WNF_STATE_KEY, SubscriptionId, (NTSTATUS)OldDescriptorStatus);
        Status = STATUS_SUCCESS;
    }

    if (!DescriptorSize)
        goto Quit;

    if (DescriptorSize < sizeof(WNF_DELIVERY_DESCRIPTOR) + WNF_MAXIMUM_DATA_SIZE)
    {
        Status = STATUS_BUFFER_TOO_SMALL;
        goto Quit;
    }

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(NewDeliveryDescriptor, DescriptorSize, sizeof(ULONGLONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            _SEH2_YIELD(goto Quit);
        }
        _SEH2_END;
    }

    Status = ExpWnfDeliverNotification(Context, NewDeliveryDescriptor, DescriptorSize);

Quit:
    KeLeaveCriticalRegion();
    return Status;
}

BOOLEAN
NTAPI
RtlEqualWnfChangeStamps(
    _In_ WNF_CHANGE_STAMP ChangeStamp1,
    _In_ WNF_CHANGE_STAMP ChangeStamp2)
{
    return ChangeStamp1 == ChangeStamp2;
}

/* TEARDOWN *******************************************************************/

/**
 * @brief Called when the last thread of a process exits.
 */
VOID
NTAPI
ExWnfProcessExit(
    _In_ PEPROCESS Process)
{
    PWNF_PROCESS_CONTEXT Context;

    Context = ExpWnfFindProcessContext(Process);
    if (!Context)
        return;

    KeEnterCriticalRegion();
    ExpWnfDeleteProcessContext(Context, FALSE);
    KeLeaveCriticalRegion();
}

/**
 * @brief Called when a process object is deleted.
 */
VOID
NTAPI
ExWnfProcessDelete(
    _In_ PEPROCESS Process)
{
    PWNF_PROCESS_CONTEXT Context;

    KeEnterCriticalRegion();

    Context = ExpWnfFindProcessContext(Process);
    if (Context)
        ExpWnfDeleteProcessContext(Context, TRUE);

    ExpWnfDeleteScopeById(WnfDataScopeProcess, &Process, sizeof(Process));

    KeLeaveCriticalRegion();
}

/**
 * @brief Called when a session goes away.
 */
VOID
NTAPI
ExWnfSessionDelete(
    _In_ ULONG SessionId)
{
    KeEnterCriticalRegion();
    ExpWnfDeleteScopeById(WnfDataScopeSession, &SessionId, sizeof(SessionId));
    KeLeaveCriticalRegion();
}

/**
 * @brief Closes the user data stores that live in a hive about to be unloaded.
 */
VOID
NTAPI
ExWnfHiveUnloaded(
    _In_ PCUNICODE_STRING HiveName)
{
    static const UNICODE_STRING UserRoot = RTL_CONSTANT_STRING(L"\\Registry\\User\\");
    PWNF_PERMANENT_DATA_STORE Store;
    UNICODE_STRING SidPart;
    UNICODE_STRING SidString;
    PLIST_ENTRY Entry;
    HANDLE Handle;

    PAGED_CODE();

    if (!HiveName || !RtlPrefixUnicodeString(&UserRoot, HiveName, TRUE))
        return;

    SidPart.Buffer = HiveName->Buffer + UserRoot.Length / sizeof(WCHAR);
    SidPart.Length = HiveName->Length - UserRoot.Length;
    SidPart.MaximumLength = SidPart.Length;
    if (SidPart.Length < 2 * sizeof(WCHAR) || SidPart.Buffer[0] != L'S' || SidPart.Buffer[1] != L'-')
        return;

    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&ExpWnfDataStoresListLock);
    for (Entry = ExpWnfDataStoresListHead.Flink; Entry != &ExpWnfDataStoresListHead; Entry = Entry->Flink)
    {
        Store = CONTAINING_RECORD(Entry, WNF_PERMANENT_DATA_STORE, Links);
        if (Store->DataScopeType != WnfDataScopeUser || !Store->Handle)
            continue;

        if (!NT_SUCCESS(RtlConvertSidToUnicodeString(&SidString, (PSID)Store->ScopeInstanceId, TRUE)))
            continue;

        if (RtlEqualUnicodeString(&SidPart, &SidString, TRUE))
        {
            ExAcquirePushLockExclusive(&Store->Lock.PushLock);
            Handle = Store->Handle;
            Store->Handle = NULL;
            ExReleasePushLockExclusive(&Store->Lock.PushLock);

            if (Handle)
                ZwClose(Handle);
        }

        RtlFreeUnicodeString(&SidString);
    }
    ExReleasePushLockShared(&ExpWnfDataStoresListLock);
    KeLeaveCriticalRegion();
}

/* EOF */
