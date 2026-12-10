/*
 * PROJECT:     ReactOS NT User-Mode DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC completion list helpers
 */

/*
 * The kernel copies messages into 64 byte blocks of the list data area, marks
 * the blocks in the bitmap and appends the block offset to the ring. Readers
 * pop the ring under the header lock and clear the bitmap once they are done.
 */

/* INCLUDES *******************************************************************/

#include <ntdll.h>
#include <ndk/lpcfuncs.h>

#define NDEBUG
#include <debug.h>

/* DATA ***********************************************************************/

#define ALPCP_LIST_EMPTY_INDEX      0xFFFFFF
#define ALPCP_LIST_BLOCK_SIZE       64
#define ALPCP_LIST_MAX_WORKERS      0xFFFF

/* FUNCTIONS ******************************************************************/

/**
 * @brief Find the attribute buffer that follows a message in the list.
 */
static
PALPC_MESSAGE_ATTRIBUTES
NTAPI
AlpcpListMessageAttributes(
    _In_ PALPC_COMPLETION_LIST_HEADER List,
    _In_ PPORT_MESSAGE PortMessage)
{
    ULONG_PTR End;

    if (!List->AttributeFlags)
        return NULL;

    End = (ULONG_PTR)PortMessage + PortMessage->u1.s1.TotalLength;
    return (PALPC_MESSAGE_ATTRIBUTES)ALIGN_UP_BY(End, sizeof(ULONGLONG));
}

NTSTATUS
NTAPI
AlpcRegisterCompletionList(
    _In_ HANDLE PortHandle,
    _Out_writes_bytes_(Size) PALPC_COMPLETION_LIST_HEADER Buffer,
    _In_ ULONG Size,
    _In_ ULONG ConcurrencyCount,
    _In_ ULONG AttributeFlags)
{
    ALPC_PORT_COMPLETION_LIST_INFORMATION Info;
    NTSTATUS Status;

    Info.Buffer = Buffer;
    Info.Size = Size;
    Info.ConcurrencyCount = ConcurrencyCount;
    Info.AttributeFlags = AttributeFlags;

    Status = NtAlpcSetInformation(PortHandle,
                                  AlpcRegisterCompletionListInformation,
                                  &Info,
                                  sizeof(Info));
    if (!NT_SUCCESS(Status))
        return Status;

    /* The kernel formats the header; the lock is ours to set up */
    RtlInitializeSRWLock(&Buffer->UserLock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
AlpcUnregisterCompletionList(
    _In_ HANDLE PortHandle)
{
    return NtAlpcSetInformation(PortHandle, AlpcUnregisterCompletionListInformation, NULL, 0);
}

NTSTATUS
NTAPI
AlpcRundownCompletionList(
    _In_ HANDLE PortHandle)
{
    return NtAlpcSetInformation(PortHandle, AlpcCompletionListRundownInformation, NULL, 0);
}

NTSTATUS
NTAPI
AlpcAdjustCompletionListConcurrencyCount(
    _In_ HANDLE PortHandle,
    _In_ ULONG ConcurrencyCount)
{
    return NtAlpcSetInformation(PortHandle,
                                AlpcAdjustCompletionListConcurrencyCountInformation,
                                &ConcurrencyCount,
                                sizeof(ConcurrencyCount));
}

/**
 * @brief Count the calling thread as a list worker. Fails once the count is saturated.
 */
BOOLEAN
NTAPI
AlpcRegisterCompletionListWorkerThread(
    _Inout_ PVOID CompletionList)
{
    PALPC_COMPLETION_LIST_HEADER List = CompletionList;
    ALPC_COMPLETION_LIST_STATE Old, New;

    for (;;)
    {
        Old.u1.Value = *(volatile ULONGLONG *)&List->State.u1.Value;
        if (Old.u1.s1.ActiveThreadCount == ALPCP_LIST_MAX_WORKERS)
            return FALSE;

        New = Old;
        New.u1.s1.ActiveThreadCount += 1;
        if (InterlockedCompareExchange64((volatile LONG64 *)&List->State.u1.Value,
                                         (LONG64)New.u1.Value,
                                         (LONG64)Old.u1.Value) == (LONG64)Old.u1.Value)
        {
            return TRUE;
        }
    }
}

/**
 * @brief Drop the calling thread as a list worker. Refused while messages are still queued.
 */
BOOLEAN
NTAPI
AlpcUnregisterCompletionListWorkerThread(
    _Inout_ PVOID CompletionList)
{
    PALPC_COMPLETION_LIST_HEADER List = CompletionList;
    ALPC_COMPLETION_LIST_STATE Old, New;

    for (;;)
    {
        Old.u1.Value = *(volatile ULONGLONG *)&List->State.u1.Value;
        if (!Old.u1.s1.ActiveThreadCount || (Old.u1.s1.Head != ALPCP_LIST_EMPTY_INDEX))
            return FALSE;

        New = Old;
        New.u1.s1.ActiveThreadCount -= 1;
        if (InterlockedCompareExchange64((volatile LONG64 *)&List->State.u1.Value,
                                         (LONG64)New.u1.Value,
                                         (LONG64)Old.u1.Value) == (LONG64)Old.u1.Value)
        {
            return TRUE;
        }
    }
}

/**
 * @brief Take the oldest message off the ring.
 *
 * @param[out] MessageAttributes
 * The attribute buffer of the message, or NULL when the list carries none.
 *
 * @return The message inside the list, or NULL when the ring is empty.
 */
PPORT_MESSAGE
NTAPI
AlpcGetMessageFromCompletionList(
    _In_ PVOID CompletionList,
    _Out_opt_ PALPC_MESSAGE_ATTRIBUTES *MessageAttributes)
{
    PALPC_COMPLETION_LIST_HEADER List = CompletionList;
    volatile ULONG *Ring = (volatile ULONG *)((PUCHAR)List + List->ListOffset);
    ULONG Entries = List->ListSize / sizeof(ULONG);
    ALPC_COMPLETION_LIST_STATE Old, New;
    PPORT_MESSAGE PortMessage = NULL;
    ULONG Offset;

    RtlAcquireSRWLockExclusive(&List->UserLock);

    for (;;)
    {
        Old.u1.Value = *(volatile ULONGLONG *)&List->State.u1.Value;
        if ((Old.u1.s1.Head == ALPCP_LIST_EMPTY_INDEX) ||
            (Old.u1.s1.Head >= Entries) ||
            (Old.u1.s1.Tail >= Entries))
        {
            goto Done;
        }

        Offset = Ring[Old.u1.s1.Head];
        New = Old;
        if (Old.u1.s1.Head == Old.u1.s1.Tail)
        {
            /* Last entry: the ring goes back to empty, the worker count stays */
            New.u1.s1.Head = ALPCP_LIST_EMPTY_INDEX;
            New.u1.s1.Tail = ALPCP_LIST_EMPTY_INDEX;
        }
        else
        {
            New.u1.s1.Head = (Old.u1.s1.Head + 1) % Entries;
        }

        if (InterlockedCompareExchange64((volatile LONG64 *)&List->State.u1.Value,
                                         (LONG64)New.u1.Value,
                                         (LONG64)Old.u1.Value) == (LONG64)Old.u1.Value)
        {
            break;
        }
    }

    PortMessage = (PPORT_MESSAGE)((PUCHAR)List + List->DataOffset + Offset);
    if (MessageAttributes)
        *MessageAttributes = AlpcpListMessageAttributes(List, PortMessage);

Done:
    RtlReleaseSRWLockExclusive(&List->UserLock);
    return PortMessage;
}

/**
 * @brief Give the blocks of a message back to the kernel. Messages outside the data area are ignored.
 */
VOID
NTAPI
AlpcFreeCompletionListMessage(
    _Inout_ PVOID CompletionList,
    _In_ PPORT_MESSAGE PortMessage)
{
    PALPC_COMPLETION_LIST_HEADER List = CompletionList;
    volatile LONG *Bitmap = (volatile LONG *)((PUCHAR)List + List->BitmapOffset);
    ULONG_PTR Data, Start, End;
    ULONG First, Count, Bit, Take;
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    LONG Mask;

    if ((ULONG_PTR)PortMessage & (ALPCP_LIST_BLOCK_SIZE - 1))
        return;

    Start = (ULONG_PTR)PortMessage;
    End = Start + PortMessage->u1.s1.TotalLength;
    Attributes = AlpcpListMessageAttributes(List, PortMessage);
    if (Attributes)
        End = (ULONG_PTR)Attributes + List->AttributeSize;

    Data = (ULONG_PTR)List + List->DataOffset;
    if ((Start >= End) || (Start < Data) || (End > Data + List->DataSize))
        return;

    First = (ULONG)((Start - Data) / ALPCP_LIST_BLOCK_SIZE);
    Count = (ULONG)((End - Data + ALPCP_LIST_BLOCK_SIZE - 1) / ALPCP_LIST_BLOCK_SIZE) - First;

    while (Count)
    {
        Bit = First % 32;
        Take = min(32 - Bit, Count);
        Mask = (Take == 32) ? (LONG)MAXULONG : (LONG)(((1UL << Take) - 1) << Bit);
        InterlockedAnd(&Bitmap[First / 32], ~Mask);
        First += Take;
        Count -= Take;
    }

    InterlockedIncrement((volatile LONG *)&List->ReturnCount);
}

ULONG
NTAPI
AlpcGetOutstandingCompletionListMessageCount(
    _In_ PVOID CompletionList)
{
    PALPC_COMPLETION_LIST_HEADER List = CompletionList;

    return List->PostCount - List->ReturnCount;
}

VOID
NTAPI
AlpcGetCompletionListLastMessageInformation(
    _In_ PVOID CompletionList,
    _Out_ PULONG LastMessageId,
    _Out_ PULONG LastCallbackId)
{
    PALPC_COMPLETION_LIST_HEADER List = CompletionList;

    *LastMessageId = List->LastMessageId;
    *LastCallbackId = List->LastCallbackId;
}

PALPC_MESSAGE_ATTRIBUTES
NTAPI
AlpcGetCompletionListMessageAttributes(
    _In_ PVOID CompletionList,
    _In_ PPORT_MESSAGE PortMessage)
{
    return AlpcpListMessageAttributes(CompletionList, PortMessage);
}
