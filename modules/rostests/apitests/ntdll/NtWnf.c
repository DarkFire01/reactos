/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the Windows Notification Facility
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/* Query and update rights of a state name */
#define WNF_TEST_QUERY      0x00000001
#define WNF_TEST_UPDATE     0x00000002
#define WNF_TEST_ALL        0x001F0013

typedef struct _WNF_TEST_SD
{
    SECURITY_DESCRIPTOR Descriptor;
    UCHAR AclBuffer[64];
} WNF_TEST_SD, *PWNF_TEST_SD;

typedef struct _WNF_TEST_SINK
{
    HANDLE Event;
    LONG Calls;
    WNF_CHANGE_STAMP Stamps[4];
    ULONG LastLength;
    ULONG LastValue;
    BOOLEAN LastHadBuffer;
    BOOLEAN RetryFirst;
} WNF_TEST_SINK, *PWNF_TEST_SINK;

static const GUID WnfTestTypeA = { 0x6c1f4e2a, 0x1d3b, 0x4f7e, { 0x9a, 0x51, 0x30, 0x2c, 0x77, 0x18, 0xe4, 0x05 } };
static const GUID WnfTestTypeB = { 0x0b8d2c71, 0x52a6, 0x4c19, { 0x8e, 0x02, 0x6f, 0x4a, 0x11, 0xd3, 0x9c, 0x7b } };

static
VOID
WnfTestBuildSd(
    _Out_ PWNF_TEST_SD Sd,
    _In_ ACCESS_MASK EveryoneAccess)
{
    static SID_IDENTIFIER_AUTHORITY WorldAuthority = { SECURITY_WORLD_SID_AUTHORITY };
    UCHAR SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID Everyone = (PSID)SidBuffer;
    PACL Acl = (PACL)Sd->AclBuffer;

    RtlInitializeSid(Everyone, &WorldAuthority, 1);
    *RtlSubAuthoritySid(Everyone, 0) = SECURITY_WORLD_RID;

    RtlCreateSecurityDescriptor(&Sd->Descriptor, SECURITY_DESCRIPTOR_REVISION);
    RtlCreateAcl(Acl, sizeof(Sd->AclBuffer), ACL_REVISION);
    RtlAddAccessAllowedAce(Acl, ACL_REVISION, EveryoneAccess, Everyone);
    RtlSetDaclSecurityDescriptor(&Sd->Descriptor, TRUE, Acl, FALSE);
}

static
NTSTATUS
WnfTestCreate(
    _Out_ PWNF_STATE_NAME StateName,
    _In_ WNF_DATA_SCOPE DataScope,
    _In_opt_ const GUID *TypeId,
    _In_ ULONG MaximumSize,
    _In_ ACCESS_MASK EveryoneAccess)
{
    WNF_TEST_SD Sd;

    WnfTestBuildSd(&Sd, EveryoneAccess);
    return NtCreateWnfStateName(StateName,
                                WnfTemporaryStateName,
                                DataScope,
                                FALSE,
                                (PCWNF_TYPE_ID)TypeId,
                                MaximumSize,
                                &Sd.Descriptor);
}

static
ULONGLONG
WnfTestDecode(
    _In_ const WNF_STATE_NAME *StateName)
{
    ULONGLONG Value;

    RtlCopyMemory(&Value, StateName, sizeof(Value));
    return Value ^ WNF_STATE_KEY;
}

static
NTSTATUS
WnfTestWait(
    _In_ HANDLE Event,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * Milliseconds;
    return NtWaitForSingleObject(Event, FALSE, &Timeout);
}

static
NTSTATUS
NTAPI
WnfTestCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    PWNF_TEST_SINK Sink = CallbackContext;
    LONG Call;

    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(TypeId);

    Call = InterlockedIncrement(&Sink->Calls);
    if (Call <= (LONG)RTL_NUMBER_OF(Sink->Stamps))
        Sink->Stamps[Call - 1] = ChangeStamp;

    Sink->LastLength = Length;
    Sink->LastHadBuffer = (Buffer != NULL);
    if (Buffer && Length >= sizeof(ULONG))
        Sink->LastValue = *(const ULONG *)Buffer;

    if (Sink->RetryFirst && Call == 1)
        return STATUS_RETRY;

    NtSetEvent(Sink->Event, NULL);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
WnfTestQueryCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_opt_ PWNF_TYPE_ID TypeId,
    _In_opt_ PVOID CallbackContext,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    PULONG Value = CallbackContext;

    UNREFERENCED_PARAMETER(StateName);
    UNREFERENCED_PARAMETER(ChangeStamp);
    UNREFERENCED_PARAMETER(TypeId);

    if (Length != sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;

    *Value = *(const ULONG *)Buffer;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
WnfTestCompletion(
    _In_opt_ PVOID CallbackContext)
{
    InterlockedExchange((PLONG)CallbackContext, TRUE);
}

static
VOID
Test_CreateParameters(VOID)
{
    WNF_STATE_NAME StateName;
    WNF_TEST_SD Sd;
    NTSTATUS Status;

    WnfTestBuildSd(&Sd, WNF_TEST_ALL);

    Status = NtCreateWnfStateName(&StateName, WnfWellKnownStateName, WnfDataScopeMachine, FALSE, NULL, 16, &Sd.Descriptor);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtCreateWnfStateName(&StateName, WnfTemporaryStateName, WnfDataScopePhysicalMachine, FALSE, NULL, 16, &Sd.Descriptor);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtCreateWnfStateName(&StateName, WnfTemporaryStateName, WnfDataScopeProcess, FALSE, NULL, 16, &Sd.Descriptor);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtCreateWnfStateName(&StateName, WnfTemporaryStateName, WnfDataScopeMachine, TRUE, NULL, 16, &Sd.Descriptor);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtCreateWnfStateName(&StateName, WnfTemporaryStateName, WnfDataScopeMachine, FALSE, NULL, WNF_MAXIMUM_DATA_SIZE + 1, &Sd.Descriptor);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtCreateWnfStateName(&StateName, WnfTemporaryStateName, WnfDataScopeMachine, FALSE, NULL, 16, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
}

static
VOID
Test_CreateQueryDelete(VOID)
{
    WNF_STATE_NAME StateName;
    WNF_CHANGE_STAMP Stamp;
    ULONG Value, Size, Info;
    UCHAR Big[32];
    ULONGLONG Decoded;
    NTSTATUS Status;

    Status = WnfTestCreate(&StateName, WnfDataScopeMachine, NULL, sizeof(ULONG) * 4, WNF_TEST_ALL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* Version 1, temporary lifetime, machine scope */
    Decoded = WnfTestDecode(&StateName);
    ok_eq_ulong((ULONG)(Decoded & 0xF), 1UL);
    ok_eq_ulong((ULONG)((Decoded >> 4) & 0x3), (ULONG)WnfTemporaryStateName);
    ok_eq_ulong((ULONG)((Decoded >> 6) & 0xF), (ULONG)WnfDataScopeMachine);
    ok_eq_ulong((ULONG)(Decoded & 0x400), 0UL);

    Info = 0;
    Status = NtQueryWnfStateNameInformation(&StateName, WnfInfoStateNameExist, NULL, &Info, sizeof(Info));
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Info, 1UL);

    Status = NtQueryWnfStateNameInformation(&StateName, WnfInfoStateNameExist, NULL, &Info, sizeof(USHORT));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtQueryWnfStateNameInformation(&StateName, (WNF_STATE_NAME_INFORMATION)7, NULL, &Info, sizeof(Info));
    ok_ntstatus(Status, STATUS_INVALID_INFO_CLASS);

    /* No data yet */
    Stamp = 0xDEAD;
    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Stamp, 0UL);
    ok_eq_ulong(Size, 0UL);

    /* Each update moves the change stamp */
    Value = 0x1111;
    Status = NtUpdateWnfStateData(&StateName, &Value, sizeof(Value), NULL, NULL, 0, FALSE);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Value = 0;
    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Stamp, 1UL);
    ok_eq_ulong(Size, (ULONG)sizeof(Value));
    ok_eq_ulong(Value, 0x1111UL);

    /* Size limits */
    RtlZeroMemory(Big, sizeof(Big));
    Status = NtUpdateWnfStateData(&StateName, Big, sizeof(Big), NULL, NULL, 0, FALSE);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Size = sizeof(USHORT);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(Size, (ULONG)sizeof(Value));

    /* Change stamp check */
    Value = 0x2222;
    Status = RtlTestAndPublishWnfStateData(StateName, NULL, &Value, sizeof(Value), NULL, 1);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Value = 0x3333;
    Status = RtlTestAndPublishWnfStateData(StateName, NULL, &Value, sizeof(Value), NULL, 1);
    ok_ntstatus(Status, STATUS_UNSUCCESSFUL);

    Value = 0;
    Status = RtlQueryWnfStateData(&Stamp, StateName, WnfTestQueryCallback, &Value, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Stamp, 2UL);
    ok_eq_ulong(Value, 0x2222UL);

    /* Explicit scopes do not apply to machine names */
    Value = 0;
    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, &Value, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Deleting the data keeps the name */
    Status = NtDeleteWnfStateData(&StateName, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Size, 0UL);

    Status = NtDeleteWnfStateName(&StateName);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Info = 1;
    Status = NtQueryWnfStateNameInformation(&StateName, WnfInfoStateNameExist, NULL, &Info, sizeof(Info));
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Info, 0UL);

    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_OBJECT_NAME_NOT_FOUND);
}

static
VOID
Test_Scopes(VOID)
{
    WNF_STATE_NAME SessionName, UserName;
    WNF_CHANGE_STAMP Stamp;
    ULONG Value, Size, SessionId;
    NTSTATUS Status;

    Status = WnfTestCreate(&SessionName, WnfDataScopeSession, NULL, sizeof(ULONG), WNF_TEST_ALL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_eq_ulong((ULONG)((WnfTestDecode(&SessionName) >> 6) & 0xF), (ULONG)WnfDataScopeSession);

        Value = 0x5E55;
        Status = NtUpdateWnfStateData(&SessionName, &Value, sizeof(Value), NULL, NULL, 0, FALSE);
        ok_ntstatus(Status, STATUS_SUCCESS);

        Value = 0;
        Size = sizeof(Value);
        Status = NtQueryWnfStateData(&SessionName, NULL, NULL, &Stamp, &Value, &Size);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_ulong(Value, 0x5E55UL);

        /* A session that does not exist */
        SessionId = 0xFFFF;
        Size = sizeof(Value);
        Status = NtQueryWnfStateData(&SessionName, NULL, &SessionId, &Stamp, &Value, &Size);
        ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

        /* Naming a session explicitly needs the TCB privilege */
        SessionId = NtCurrentPeb()->SessionId;
        Size = sizeof(Value);
        Status = NtQueryWnfStateData(&SessionName, NULL, &SessionId, &Stamp, &Value, &Size);
        ok(Status == STATUS_PRIVILEGE_NOT_HELD || Status == STATUS_SUCCESS, "Status = 0x%08lx\n", Status);

        Status = NtDeleteWnfStateName(&SessionName);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    Status = WnfTestCreate(&UserName, WnfDataScopeUser, NULL, sizeof(ULONG), WNF_TEST_ALL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_eq_ulong((ULONG)((WnfTestDecode(&UserName) >> 6) & 0xF), (ULONG)WnfDataScopeUser);

        Value = 0x05E7;
        Status = NtUpdateWnfStateData(&UserName, &Value, sizeof(Value), NULL, NULL, 0, FALSE);
        ok_ntstatus(Status, STATUS_SUCCESS);

        Value = 0;
        Size = sizeof(Value);
        Status = NtQueryWnfStateData(&UserName, NULL, NULL, &Stamp, &Value, &Size);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_ulong(Value, 0x05E7UL);

        Status = NtDeleteWnfStateName(&UserName);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }
}

static
VOID
Test_TypeId(VOID)
{
    WNF_STATE_NAME StateName;
    WNF_CHANGE_STAMP Stamp;
    ULONG Value, Size;
    NTSTATUS Status;

    Status = WnfTestCreate(&StateName, WnfDataScopeMachine, &WnfTestTypeA, sizeof(ULONG), WNF_TEST_ALL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Value = 7;
    Status = NtUpdateWnfStateData(&StateName, &Value, sizeof(Value), NULL, NULL, 0, FALSE);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtUpdateWnfStateData(&StateName, &Value, sizeof(Value), (PCWNF_TYPE_ID)&WnfTestTypeB, NULL, 0, FALSE);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = NtUpdateWnfStateData(&StateName, &Value, sizeof(Value), (PCWNF_TYPE_ID)&WnfTestTypeA, NULL, 0, FALSE);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Value = 0;
    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, (PCWNF_TYPE_ID)&WnfTestTypeA, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Value, 7UL);

    Status = NtDeleteWnfStateName(&StateName);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

static
VOID
Test_AccessDenied(VOID)
{
    WNF_STATE_NAME StateName;
    WNF_CHANGE_STAMP Stamp;
    ULONG Value, Size;
    NTSTATUS Status;

    Status = WnfTestCreate(&StateName, WnfDataScopeMachine, NULL, sizeof(ULONG), WNF_TEST_QUERY);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Value = 1;
    Status = NtUpdateWnfStateData(&StateName, &Value, sizeof(Value), NULL, NULL, 0, FALSE);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    Size = sizeof(Value);
    Status = NtQueryWnfStateData(&StateName, NULL, NULL, &Stamp, &Value, &Size);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* Asking about subscribers takes the update right */
    Status = NtQueryWnfStateNameInformation(&StateName, WnfInfoSubscribersPresent, NULL, &Value, sizeof(Value));
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    Status = NtDeleteWnfStateName(&StateName);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
}

static
VOID
Test_Subscriptions(VOID)
{
    WNF_STATE_NAME StateName;
    WNF_TEST_SINK Sink;
    PVOID Subscription;
    LARGE_INTEGER Delay;
    volatile LONG Completed;
    ULONG Tries;
    ULONG Value, Events;
    ULONG Group1, Group2;
    NTSTATUS Status;

    ok_eq_bool(RtlEqualWnfChangeStamps(3, 3), TRUE);
    ok_eq_bool(RtlEqualWnfChangeStamps(3, 4), FALSE);

    Group1 = RtlAllocateWnfSerializationGroup();
    Group2 = RtlAllocateWnfSerializationGroup();
    ok(Group1 != 0 && Group2 != 0 && Group1 != Group2, "Groups %lu and %lu\n", Group1, Group2);

    Status = WnfTestCreate(&StateName, WnfDataScopeMachine, NULL, sizeof(ULONG), WNF_TEST_ALL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    RtlZeroMemory(&Sink, sizeof(Sink));
    Status = NtCreateEvent(&Sink.Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = RtlSubscribeWnfStateChangeNotification(&Subscription, StateName, 0, WnfTestCallback, &Sink, (PCWNF_TYPE_ID)&WnfTestTypeA, 0);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = RtlRegisterForWnfMetaNotification(&Subscription, StateName, WNF_EVENT_DATA_CHANGED, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    ok(Subscription == NULL, "Subscription = %p\n", Subscription);

    Status = RtlWaitForWnfMetaNotification(StateName, WNF_EVENT_DATA_CHANGED, 0, NULL, &Events);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Nobody listens yet */
    Events = 0;
    Status = RtlWaitForWnfMetaNotification(StateName, WNF_EVENT_NO_SUBSCRIBERS, 0, NULL, &Events);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Events, (ULONG)WNF_EVENT_NO_SUBSCRIBERS);

    /* Data published before subscribing arrives right away */
    Value = 0xA1;
    Status = RtlPublishWnfStateData(StateName, NULL, &Value, sizeof(Value), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = RtlSubscribeWnfStateChangeNotification(&Subscription, StateName, 0, WnfTestCallback, &Sink, NULL, Group1);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = WnfTestWait(Sink.Event, 5000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_long(Sink.Calls, 1L);
    ok_eq_ulong(Sink.Stamps[0], 1UL);
    ok_eq_ulong(Sink.LastValue, 0xA1UL);

    Value = 0xA2;
    Status = RtlPublishWnfStateData(StateName, NULL, &Value, sizeof(Value), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = WnfTestWait(Sink.Event, 5000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_long(Sink.Calls, 2L);
    ok_eq_ulong(Sink.Stamps[1], 2UL);
    ok_eq_ulong(Sink.LastValue, 0xA2UL);

    /* Meta events see the subscription */
    Events = 0;
    Status = RtlWaitForWnfMetaNotification(StateName, WNF_EVENT_SUBSCRIBERS_PRESENT, 1000, NULL, &Events);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Events, (ULONG)WNF_EVENT_SUBSCRIBERS_PRESENT);

    Value = 0;
    Status = RtlQueryWnfMetaNotification(&StateName, WnfInfoSubscribersPresent, NULL, &Value, sizeof(Value));
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Value, 1UL);

    Status = RtlUnsubscribeWnfStateChangeNotification(Subscription);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* A callback returning STATUS_RETRY is called again with the same data */
    RtlZeroMemory(Sink.Stamps, sizeof(Sink.Stamps));
    Sink.Calls = 0;
    Sink.RetryFirst = TRUE;
    Status = RtlSubscribeWnfStateChangeNotification(&Subscription, StateName, 2, WnfTestCallback, &Sink, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Value = 0xA3;
        Status = RtlPublishWnfStateData(StateName, NULL, &Value, sizeof(Value), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);

        Status = WnfTestWait(Sink.Event, 5000);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_long(Sink.Calls, 2L);
        ok_eq_ulong(Sink.Stamps[0], 3UL);
        ok_eq_ulong(Sink.Stamps[1], 3UL);

        /* The callback may still be returning, the completion comes after it */
        Completed = FALSE;
        Status = RtlUnsubscribeWnfNotificationWithCompletionCallback(Subscription, WnfTestCompletion, (PVOID)&Completed);
        ok_ntstatus(Status, STATUS_SUCCESS);

        Delay.QuadPart = -10000LL * 10;
        for (Tries = 0; Tries < 500 && !Completed; Tries++)
            NtDelayExecution(FALSE, &Delay);
        ok_eq_long(Completed, (LONG)TRUE);
    }

    /* Deleting the name ends with a call without data */
    RtlZeroMemory(Sink.Stamps, sizeof(Sink.Stamps));
    Sink.Calls = 0;
    Sink.RetryFirst = FALSE;
    Status = RtlSubscribeWnfStateChangeNotification(&Subscription, StateName, 3, WnfTestCallback, &Sink, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtDeleteWnfStateName(&StateName);
        ok_ntstatus(Status, STATUS_SUCCESS);

        Status = WnfTestWait(Sink.Event, 5000);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_long(Sink.Calls, 1L);
        ok_eq_ulong(Sink.Stamps[0], 0UL);
        ok_eq_bool(Sink.LastHadBuffer, FALSE);
        ok_eq_ulong(Sink.LastLength, 0UL);

        Status = RtlUnsubscribeWnfNotificationWaitForCompletion(Subscription);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NtClose(Sink.Event);
        return;
    }

Cleanup:
    if (Sink.Event)
        NtClose(Sink.Event);
    NtDeleteWnfStateName(&StateName);
}

START_TEST(NtWnf)
{
    Test_CreateParameters();
    Test_CreateQueryDelete();
    Test_Scopes();
    Test_TypeId();
    Test_AccessDenied();
    Test_Subscriptions();
}
