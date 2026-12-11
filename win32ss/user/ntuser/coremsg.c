/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Per thread completion port that CoreMessaging uses to wake a message loop
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMsgQ);

#define USERTAG_COREMESSAGING       'mcsU'

/* Message the slot windows receive, and its wParam values */
#define USER_CM_MESSAGE             0x0060
#define USER_CM_DISPATCH            0   /* sent by ScheduleDispatchNotification */
#define USER_CM_COMPLETIONS         1   /* posted, the slot list went from empty to filled */
#define USER_CM_POST_FAILED         2   /* sent, posting USER_CM_COMPLETIONS failed */
#define USER_CM_READ_FAULT          3   /* sent, the slot list head could not be read */
#define USER_CM_WRITE_FAULT         4   /* sent, the node could not be linked */
#define USER_CM_BAD_CONTEXT         8   /* sent to every slot window, lParam is the context */

/* Drain owner meaning "no slot", so every slot may post */
#define USER_CM_NO_OWNER            0x80000000

/* Packet contexts with the top bit set belong to win32k */
#define USER_CM_CONTEXT_WAIT        0x80000000
#define USER_CM_CONTEXT_MARKER      0x80000001
#define USER_CM_CONTEXT_STOP        0x80000002

/* The pump checks for a closed port this often even if the stop packet never arrives */
#define USER_CM_PUMP_TIMEOUT        (-50000000LL)

typedef NTSTATUS
(NTAPI *PUSER_CM_CREATE_PORT)(
    _Out_ PHANDLE PortHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ ULONG Concurrency);

typedef NTSTATUS
(NTAPI *PUSER_CM_REMOVE_PACKET)(
    _In_ HANDLE PortHandle,
    _Out_ PVOID *KeyContext,
    _Out_ PVOID *ApcContext,
    _Out_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_opt_ PLARGE_INTEGER Timeout);

typedef NTSTATUS
(NTAPI *PUSER_CM_QUEUE_PACKET)(
    _In_ HANDLE PortHandle,
    _In_ PVOID KeyContext,
    _In_ PVOID ApcContext,
    _In_ NTSTATUS Status,
    _In_ ULONG Information);

typedef struct _USER_CM_PORT
{
    LONG RefCount;              /* one for the thread, one for the pump */
    volatile BOOLEAN Closing;
    KSPIN_LOCK Lock;
    LIST_ENTRY Pending;         /* USER_CM_PACKET, moved here by the pump */
    HANDLE KernelHandle;
    HANDLE UserHandle;          /* in the thread's process, protected from close */
    PKEVENT WakeEvent;          /* the thread's queue event */
} USER_CM_PORT, *PUSER_CM_PORT;

typedef struct _USER_CM_PACKET
{
    LIST_ENTRY ListEntry;
    PVOID KeyContext;
    ULONG_PTR ApcContext;
} USER_CM_PACKET, *PUSER_CM_PACKET;

/* Resolved at run time so win32k still loads on a kernel that does not export them */
static PUSER_CM_CREATE_PORT gpfnCmCreatePort;
static PUSER_CM_REMOVE_PACKET gpfnCmRemovePacket;
static PUSER_CM_QUEUE_PACKET gpfnCmQueuePacket;

static
PVOID
UserCmFindRoutine(
    _In_ PCWSTR Name)
{
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Name);
    return MmGetSystemRoutineAddress(&String);
}

static
BOOLEAN
UserCmResolveRoutines(VOID)
{
    if (gpfnCmCreatePort && gpfnCmRemovePacket && gpfnCmQueuePacket)
        return TRUE;

    gpfnCmCreatePort = (PUSER_CM_CREATE_PORT)UserCmFindRoutine(L"ZwCreateIoCompletion");
    gpfnCmRemovePacket = (PUSER_CM_REMOVE_PACKET)UserCmFindRoutine(L"ZwRemoveIoCompletion");
    gpfnCmQueuePacket = (PUSER_CM_QUEUE_PACKET)UserCmFindRoutine(L"ZwSetIoCompletion");

    if (!gpfnCmCreatePort || !gpfnCmRemovePacket || !gpfnCmQueuePacket)
    {
        ERR("The kernel does not export the completion port routines\n");
        return FALSE;
    }
    return TRUE;
}

static
VOID
UserCmDereferencePort(
    _In_ PUSER_CM_PORT Port)
{
    PLIST_ENTRY Entry;

    if (InterlockedDecrement(&Port->RefCount) != 0)
        return;

    while (!IsListEmpty(&Port->Pending))
    {
        Entry = RemoveHeadList(&Port->Pending);
        ExFreePoolWithTag(CONTAINING_RECORD(Entry, USER_CM_PACKET, ListEntry), USERTAG_COREMESSAGING);
    }

    ObDereferenceObject(Port->WakeEvent);
    ZwClose(Port->KernelHandle);
    ExFreePoolWithTag(Port, USERTAG_COREMESSAGING);
}

/**
 * @brief
 * Moves every packet of the port to the pending list and wakes the thread.
 * A kernel queue can not take part in a multiple object wait here, so this thread
 * is the one waiter on the port and the GUI thread keeps waiting on its queue event.
 */
static
VOID
NTAPI
UserCmPumpThread(
    _In_ PVOID Context)
{
    PUSER_CM_PORT Port = Context;
    PUSER_CM_PACKET Packet;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Timeout, Delay;
    PVOID KeyContext, ApcContext;
    NTSTATUS Status;
    KIRQL OldIrql;

    Timeout.QuadPart = USER_CM_PUMP_TIMEOUT;
    Delay.QuadPart = -100000LL;

    while (!Port->Closing)
    {
        Status = gpfnCmRemovePacket(Port->KernelHandle, &KeyContext, &ApcContext, &Iosb, &Timeout);
        if (Status == STATUS_TIMEOUT)
            continue;
        if (!NT_SUCCESS(Status))
            break;
        if (KeyContext == Port && (ULONG_PTR)ApcContext == USER_CM_CONTEXT_STOP)
            break;

        Packet = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Packet), USERTAG_COREMESSAGING);
        while (!Packet && !Port->Closing)
        {
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
            Packet = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Packet), USERTAG_COREMESSAGING);
        }
        if (!Packet)
            break;

        Packet->KeyContext = KeyContext;
        Packet->ApcContext = (ULONG_PTR)ApcContext;

        KeAcquireSpinLock(&Port->Lock, &OldIrql);
        InsertTailList(&Port->Pending, &Packet->ListEntry);
        KeReleaseSpinLock(&Port->Lock, OldIrql);

        KeSetEvent(Port->WakeEvent, IO_NO_INCREMENT, FALSE);
    }

    UserCmDereferencePort(Port);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
UserCmCreatePort(
    _In_ PTHREADINFO pti)
{
    PUSER_CM_PORT Port;
    OBJECT_ATTRIBUTES Attributes;
    OBJECT_HANDLE_FLAG_INFORMATION HandleFlags;
    HANDLE ThreadHandle;
    PVOID Object;
    NTSTATUS Status;

    if (!UserCmResolveRoutines())
        return STATUS_NOT_SUPPORTED;

    Port = ExAllocatePoolZero(NonPagedPool, sizeof(*Port), USERTAG_COREMESSAGING);
    if (!Port)
        return STATUS_NO_MEMORY;

    Port->RefCount = 1;
    KeInitializeSpinLock(&Port->Lock);
    InitializeListHead(&Port->Pending);

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = gpfnCmCreatePort(&Port->KernelHandle, IO_COMPLETION_ALL_ACCESS, &Attributes, 1);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Port, USERTAG_COREMESSAGING);
        return Status;
    }

    ObReferenceObject(pti->pEventQueueServer);
    Port->WakeEvent = pti->pEventQueueServer;

    /* Hand the same port to the process, the way the thread's queue event is handed out */
    Status = ObReferenceObjectByHandle(Port->KernelHandle, 0, NULL, KernelMode, &Object, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ObOpenObjectByPointer(Object,
                                       0,
                                       NULL,
                                       IO_COMPLETION_ALL_ACCESS,
                                       NULL,
                                       KernelMode,
                                       &Port->UserHandle);
        ObDereferenceObject(Object);
    }
    if (!NT_SUCCESS(Status))
    {
        UserCmDereferencePort(Port);
        return Status;
    }

    HandleFlags.Inherit = FALSE;
    HandleFlags.ProtectFromClose = TRUE;
    ObSetHandleAttributes(Port->UserHandle, &HandleFlags, KernelMode);

    Port->RefCount += 1;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&ThreadHandle,
                                  THREAD_ALL_ACCESS,
                                  &Attributes,
                                  NULL,
                                  NULL,
                                  UserCmPumpThread,
                                  Port);
    if (!NT_SUCCESS(Status))
    {
        Port->RefCount -= 1;
        HandleFlags.ProtectFromClose = FALSE;
        ObSetHandleAttributes(Port->UserHandle, &HandleFlags, KernelMode);
        ObCloseHandle(Port->UserHandle, KernelMode);
        UserCmDereferencePort(Port);
        return Status;
    }
    ZwClose(ThreadHandle);

    pti->CmPort = Port;
    return STATUS_SUCCESS;
}

static
BOOLEAN
UserCmHasWindows(
    _In_ PTHREADINFO pti)
{
    return (pti->CmWindows[0] != NULL || pti->CmWindows[1] != NULL);
}

static
ULONG
UserCmFindSlot(
    _In_ PTHREADINFO pti,
    _In_ PWND Window)
{
    ULONG Slot;

    for (Slot = 0; Slot < RTL_NUMBER_OF(pti->CmWindows); Slot++)
    {
        if (pti->CmWindows[Slot] == Window)
            return Slot;
    }
    return USER_CM_NO_OWNER;
}

/**
 * @brief
 * Links one completed node into the user mode list of its slot.
 * The window of the slot learns about a list that went from empty to filled
 * through a posted USER_CM_COMPLETIONS, unless the drain runs for that same slot.
 */
static
VOID
co_UserCmHandleCompletion(
    _In_ PTHREADINFO pti,
    _In_ ULONG Slot,
    _In_ PVOID Node,
    _In_ ULONG DrainSlot)
{
    HWND hWnd = UserHMGetHandle(pti->CmWindows[Slot]);
    PVOID *Head = NULL;
    PVOID OldHead = NULL;
    ULONG_PTR Entry;
    ULONG Alignment;
    BOOLEAN Faulted = FALSE;

    _SEH2_TRY
    {
        Entry = ((volatile ULONG_PTR *)pti->pClientInfo)[USER_CLIENTINFO_COREMESSAGING_SLOT];
        Head = (PVOID *)(Entry + (Slot + 1) * sizeof(PVOID));
        ProbeForRead(Head, sizeof(*Head), 1);
        OldHead = *(PVOID volatile *)Head;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Faulted = TRUE;
    }
    _SEH2_END;

    if (Faulted)
    {
        co_IntSendMessage(hWnd, USER_CM_MESSAGE, USER_CM_READ_FAULT, 0);
        return;
    }

    if (OldHead == NULL && DrainSlot != Slot)
    {
        if (!UserPostMessage(hWnd, USER_CM_MESSAGE, USER_CM_COMPLETIONS, 0))
            co_IntSendMessage(hWnd, USER_CM_MESSAGE, USER_CM_POST_FAILED, 0);
    }

    Alignment = (pti->ppi->W32PF_flags & W32PF_WOW64) ? 1 : sizeof(ULONG);

    /* Only range and alignment checks, a write probe could race the owner's exchange of the head */
    _SEH2_TRY
    {
        ProbeForRead(Node, sizeof(PVOID), Alignment);
        ProbeForRead(Head, sizeof(*Head), 1);
        *(PVOID volatile *)Node = OldHead;
        *(PVOID volatile *)Head = Node;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Faulted = TRUE;
    }
    _SEH2_END;

    if (Faulted)
        co_IntSendMessage(hWnd, USER_CM_MESSAGE, USER_CM_WRITE_FAULT, 0);
}

static
VOID
co_UserCmBroadcastBadContext(
    _In_ PTHREADINFO pti,
    _In_ ULONG_PTR ApcContext)
{
    HWND hWnds[RTL_NUMBER_OF(pti->CmWindows)];
    ULONG Slot;

    for (Slot = 0; Slot < RTL_NUMBER_OF(hWnds); Slot++)
        hWnds[Slot] = pti->CmWindows[Slot] ? UserHMGetHandle(pti->CmWindows[Slot]) : NULL;

    for (Slot = 0; Slot < RTL_NUMBER_OF(hWnds); Slot++)
    {
        if (hWnds[Slot])
            co_IntSendMessage(hWnds[Slot], USER_CM_MESSAGE, USER_CM_BAD_CONTEXT, (LPARAM)ApcContext);
    }
}

/**
 * @brief
 * Handles the packets that arrived before the drain started.
 * Packets arriving while a window procedure runs are left for the next drain.
 */
static
VOID
co_UserCmDrain(
    _In_ PTHREADINFO pti,
    _In_ ULONG DrainSlot)
{
    PUSER_CM_PORT Port = pti->CmPort;
    PUSER_CM_PACKET Packet;
    LIST_ENTRY Batch;
    PLIST_ENTRY Entry;
    PVOID KeyContext;
    ULONG_PTR ApcContext;
    BOOLEAN Stop = FALSE;
    KIRQL OldIrql;

    if (!Port)
        return;

    InitializeListHead(&Batch);
    KeAcquireSpinLock(&Port->Lock, &OldIrql);
    while (!IsListEmpty(&Port->Pending))
    {
        Entry = RemoveHeadList(&Port->Pending);
        InsertTailList(&Batch, Entry);
    }
    KeReleaseSpinLock(&Port->Lock, OldIrql);

    while (!IsListEmpty(&Batch))
    {
        Entry = RemoveHeadList(&Batch);
        Packet = CONTAINING_RECORD(Entry, USER_CM_PACKET, ListEntry);
        KeyContext = Packet->KeyContext;
        ApcContext = Packet->ApcContext;
        ExFreePoolWithTag(Packet, USERTAG_COREMESSAGING);

        if (ApcContext == USER_CM_CONTEXT_WAIT)
            continue;

        if (ApcContext == USER_CM_CONTEXT_MARKER)
        {
            Stop = TRUE;
            break;
        }

        if (ApcContext >= RTL_NUMBER_OF(pti->CmWindows) || !pti->CmWindows[ApcContext])
        {
            Stop = TRUE;
            break;
        }

        co_UserCmHandleCompletion(pti, (ULONG)ApcContext, KeyContext, DrainSlot);
    }

    if (!Stop)
        return;

    /* The rest goes back in front of anything that arrived meanwhile */
    KeAcquireSpinLock(&Port->Lock, &OldIrql);
    while (!IsListEmpty(&Batch))
    {
        Entry = RemoveTailList(&Batch);
        InsertHeadList(&Port->Pending, Entry);
    }
    KeReleaseSpinLock(&Port->Lock, OldIrql);

    if (ApcContext != USER_CM_CONTEXT_MARKER)
        co_UserCmBroadcastBadContext(pti, ApcContext);
}

/**
 * @brief
 * Drain for a message loop, run when the wake mask asks for posted messages.
 * Callers holding the lock shared, like GetInputState, leave the packets queued.
 */
VOID
FASTCALL
co_UserCmDrainThreadCompletions(
    _In_ PTHREADINFO pti)
{
    if (pti->CmPort && UserCmHasWindows(pti) && UserIsEnteredExclusive())
        co_UserCmDrain(pti, USER_CM_NO_OWNER);
}

/**
 * @brief
 * Delivers a ScheduleDispatchNotification event as a sent message.
 */
VOID
FASTCALL
co_UserCmDispatchEvent(
    _In_ PTHREADINFO pti,
    _In_ HWND hWnd)
{
    PWND Window;

    Window = ValidateHwndNoErr(hWnd);
    if (Window && Window->head.pti == pti)
        co_IntSendMessage(hWnd, USER_CM_MESSAGE, USER_CM_DISPATCH, 0);
}

VOID
FASTCALL
UserCmWindowFreed(
    _In_ PWND Window)
{
    PTHREADINFO pti = Window->head.pti;
    ULONG Slot;

    if (!pti)
        return;

    Slot = UserCmFindSlot(pti, Window);
    if (Slot != USER_CM_NO_OWNER)
        UserAssignmentUnlock((PVOID *)&pti->CmWindows[Slot]);
}

VOID
FASTCALL
UserCmThreadCleanup(
    _In_ PTHREADINFO pti)
{
    PUSER_CM_PORT Port = pti->CmPort;
    OBJECT_HANDLE_FLAG_INFORMATION HandleFlags;
    ULONG Slot;

    for (Slot = 0; Slot < RTL_NUMBER_OF(pti->CmWindows); Slot++)
        UserAssignmentUnlock((PVOID *)&pti->CmWindows[Slot]);

    if (!Port)
        return;

    pti->CmPort = NULL;

    HandleFlags.Inherit = FALSE;
    HandleFlags.ProtectFromClose = FALSE;
    ObSetHandleAttributes(Port->UserHandle, &HandleFlags, KernelMode);
    ObCloseHandle(Port->UserHandle, KernelMode);

    Port->Closing = TRUE;
    gpfnCmQueuePacket(Port->KernelHandle, Port, (PVOID)(ULONG_PTR)USER_CM_CONTEXT_STOP, STATUS_SUCCESS, 0);
    UserCmDereferencePort(Port);
}

/**
 * @brief
 * Gives a window of the calling thread a completion slot.
 *
 * @return
 * The thread's completion port handle in its process, or NULL with the last error set.
 */
static
HANDLE
UserCmInitThreadIocp(
    _In_ PTHREADINFO pti,
    _In_ PWND Window,
    _In_ BOOLEAN FirstSlotOnly,
    _Out_ PULONG Slot)
{
    NTSTATUS Status;
    ULONG Free;

    if (Window->head.pti != pti)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return NULL;
    }

    if (UserCmFindSlot(pti, Window) != USER_CM_NO_OWNER)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    Free = UserCmFindSlot(pti, NULL);
    if (Free == USER_CM_NO_OWNER || (FirstSlotOnly && Free != 0))
    {
        EngSetLastError(ERROR_ALREADY_INITIALIZED);
        return NULL;
    }

    if (!pti->CmPort)
    {
        Status = UserCmCreatePort(pti);
        if (!NT_SUCCESS(Status))
        {
            EngSetLastError(Status == STATUS_NOT_SUPPORTED ? ERROR_NOT_SUPPORTED : ERROR_OUTOFMEMORY);
            return NULL;
        }
    }

    UserAssignmentLock((PVOID *)&pti->CmWindows[Free], Window);
    *Slot = Free;
    return pti->CmPort->UserHandle;
}

HANDLE
APIENTRY
NtUserInitThreadCoreMessagingIocp2(
    _In_ HWND hWnd,
    _Out_ PULONG Slot)
{
    PTHREADINFO pti;
    PWND Window;
    HANDLE Port = NULL;
    ULONG Index = 0;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    if (!Slot)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Port = UserCmInitThreadIocp(pti, Window, FALSE, &Index);
    if (!Port)
        goto Exit;

    _SEH2_TRY
    {
        ProbeForWrite(Slot, sizeof(*Slot), sizeof(ULONG));
        *Slot = Index;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        UserAssignmentUnlock((PVOID *)&pti->CmWindows[Index]);
        SetLastNtError(_SEH2_GetExceptionCode());
        Port = NULL;
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Port;
}

HANDLE
APIENTRY
NtUserInitThreadCoreMessagingIocp(
    _In_ HWND hWnd)
{
    PTHREADINFO pti;
    PWND Window;
    HANDLE Port = NULL;
    ULONG Index;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = UserGetWindowObject(hWnd);
    if (Window)
        Port = UserCmInitThreadIocp(pti, Window, TRUE, &Index);

    UserLeave();
    return Port;
}

BOOL
APIENTRY
NtUserDrainThreadCoreMessagingCompletions2(
    _In_ HWND hWnd)
{
    PTHREADINFO pti;
    PWND Window;
    ULONG Slot;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    if (!UserCmHasWindows(pti))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    Slot = UserCmFindSlot(pti, Window);
    if (Slot == USER_CM_NO_OWNER)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    co_UserCmDrain(pti, Slot);
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserDrainThreadCoreMessagingCompletions(VOID)
{
    PTHREADINFO pti;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    if (UserCmHasWindows(pti))
    {
        co_UserCmDrain(pti, 0);
        Ret = TRUE;
    }
    else
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
    }

    UserLeave();
    return Ret;
}

/**
 * @brief
 * GetQueueStatus without side effects: no change bits cleared and no drain.
 */
DWORD
APIENTRY
NtUserGetQueueStatusReadonly(
    _In_ UINT Flags)
{
    PTHREADINFO pti;
    DWORD Wanted, Present;

    UserEnterShared();
    pti = PsGetCurrentThreadWin32Thread();

    Wanted = LOWORD(Flags);
    Wanted |= Wanted << 16;
    Present = LOWORD(pti->pcti->fsChangeBits) | ((DWORD)LOWORD(pti->pcti->fsWakeBits) << 16);

    UserLeave();
    return Wanted & Present;
}

DWORD
APIENTRY
NtUserGetQueueStatus(
    _In_ UINT Flags)
{
    DWORD Ret;

    UserEnterExclusive();
    Ret = IntGetQueueStatus(Flags);
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Queues an event that sends USER_CM_MESSAGE to the window on its own thread.
 *
 * @return
 * 2 once queued, 0 on failure. 1 would mean the target refused the caller,
 * which can not happen inside one process.
 */
DWORD
APIENTRY
NtUserScheduleDispatchNotification(
    _In_ HWND hWnd)
{
    PTHREADINFO pti;
    PWND Window;
    MSG Msg;
    DWORD Ret = 0;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    if (!Window->head.pti || Window->head.pti->ppi != pti->ppi)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    RtlZeroMemory(&Msg, sizeof(Msg));
    Msg.hwnd = hWnd;
    Msg.message = WM_ASYNC_COREDISPATCH;

    /* It is waited for like a sent message but stays out of the posted message filters */
    if (MsqPostMessage(Window->head.pti,
                       &Msg,
                       FALSE,
                       QS_EVENT | QS_SENDMESSAGE,
                       POSTEVENT_COREDISPATCH,
                       0))
    {
        Ret = 2;
    }

Exit:
    UserLeave();
    return Ret;
}

HANDLE
APIENTRY
NtUserGetQueueIocp(VOID)
{
    PTHREADINFO pti;
    NTSTATUS Status;
    HANDLE Port = NULL;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    if (!pti->CmPort)
    {
        Status = UserCmCreatePort(pti);
        if (!NT_SUCCESS(Status))
            SetLastNtError(Status);
    }
    if (pti->CmPort)
        Port = pti->CmPort->UserHandle;

    UserLeave();
    return Port;
}

/* EOF */
